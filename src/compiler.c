#include "compiler.h"

#include "check.h"
#include "lexer.h"
#include "memory.h"
#include "number.h"
#include "profile.h"
#include "vm.h"

#if defined(DEBUG) || defined(NOX_ASSERTS)
    #include "debug.h"
#endif

typedef struct sParser {
    VM *vm;
    const char *chunk;  // The name of the chunk, for error messages.
    Lexer *lexer;
    // The whole source, for where an error is (nox_error_span).
    const char *source;
    const char *sourceEnd;

    Token current;
    Token previous;

    bool hadError;
    bool panic;

    // The compiler is recursive: nested expressions, blocks and functions
    // use the C stack. Past NOX_MAX_NESTING the compilation is given up
    // (aborted) instead of overflowing it.
    int nesting;
    bool aborted;

    // How many class bodies enclose what is being compiled.
    int classDepth;
    // For a check: the class whose body is being compiled, and the class
    // the next function compiled is a method of (-1: none).
    int checkClass;
    int methodClass;

    // While a target of a multiple assignment is parsed, the token that
    // ends it: the parser sees the end of the source after it. A target
    // that does not stop there (broken code) cannot compile the values and
    // the rest of the source a second time.
    const char *limit;
} Parser;

#define NOX_MAX_NESTING 256

typedef struct sLocal {
    Token identifier;
    int depth;
    bool isUpvalue;
    int info;  // Its entry in the chunk's debug information, or -1.
    bool isConstant;  // Declared with `def`: cannot be assigned to.
    // For nox_check: whether anything uses it, whether it is worth saying
    // if nothing does, and which module an import bound it to (or -1).
    bool isUsed;
    bool isReported;
    int import;
    int name;  // For nox_check_names: its declaration, or -1.
} Local;

typedef struct sUpvalue {
    uint8_t index;
    bool isLocal;
    bool isConstant;
} Upvalue;

// A handler the VM has while the code being compiled runs: that of a try
// block, or that of a defer, which catches an error to run its block and
// raises it again.
typedef struct sHandler {
    bool isDefer;
    int slot;         // Where the block of a defer is kept, as a closure.
    int scopeDepth;   // The scope a defer was written in: its block runs when that ends.
    int handlerJump;  // The OP_TRY of a defer, to patch.
} Handler;

#define NOX_MAX_HANDLERS 64

// The innermost loop being compiled, for break and continue.
typedef struct sLoop {
    struct sLoop *enclosing;
    int scopeDepth;  // Locals deeper than this are popped by break/continue.
    int breakJumps[UINT8_COUNT];
    int breakCount;
    int continueJumps[UINT8_COUNT];
    int continueCount;
    int tryDepth;  // Try blocks that break/continue would leave are ended.
} Loop;

struct sCompiler {
    struct sCompiler *enclosing;
    Loop *loop;
    int lastSet;     // Offset of the last assignment instruction, or -1.
    int lastConstant;  // Offset of the last OP_CONSTANT emitConstant wrote, or -1.
    int jumpTarget;  // The latest offset some jump lands on, or -1.
    int lastReturn;  // Where the code ended after the last return, or -1.
    // The try blocks and the defers that enclose the code being compiled,
    // outermost first: what the VM has a handler for at this point.
    Handler handlers[NOX_MAX_HANDLERS];
    int tryDepth;

    VM *vm;
    Parser *parser;

    ObjFunction *function;

    Local locals[UINT8_COUNT];
    int localCount;

    Upvalue upvalues[UINT8_COUNT];

    int scopeDepth;

    // The number of stack slots in use at the current point of the code,
    // tracked to compute the function's maxSlots.
    int slotCount;

    // Set while compiling one target of `a, b[i] = x, y;`: the target ends
    // right before the token at [storeEnd], and assigning to it stores the
    // value in stack slot [storeSlot] instead of compiling a right-hand side.
    const char *storeEnd;
    int storeSlot;
    bool stored;

    // The `init` of a class: it returns the object it was given, whatever
    // way it ends, so that making an object is a call of it.
    bool isInit;
    // The block of a defer, which is compiled as a function of its own.
    bool isDefer;
    // Nothing of the body of the function has been compiled yet: an
    // expression that is the whole body is what the function returns.
    bool bodyStart;
    // For a check: the class this function is a method of, or -1. Its
    // first parameter is the object (self).
    int classId;
};

typedef enum ePrecedence {
    PREC_NONE,
    PREC_ASSIGNMENT,  // =
    PREC_OR,          // or
    PREC_AND,         // and
    PREC_EQUALITY,    // == !=
    PREC_COMPARISON,  // < > <= >=
    PREC_BIT_OR,      // |
    PREC_BIT_XOR,     // ^
    PREC_BIT_AND,     // &
    PREC_SHIFT,       // << >>
    PREC_TERM,        // + - ..
    PREC_FACTOR,      // * / %
    PREC_UNARY,       // not ! - # ~
    PREC_POWER,       // **
    PREC_CALL,        // ()
    PREC_PRIMARY
} Precedence;

typedef void (*ParseFn)(Compiler *compiler, bool canAssign);

typedef struct sParseRule {
    ParseFn prefix;
    ParseFn infix;
    Precedence precedence;
} ParseRule;

/* Static Declarations */

static ParseRule *getRule(TokenType type);
static void statement(Compiler *compiler);

/* Parser */

static void syntaxErrorAtV(Parser *parser, Token *token, const char *message, va_list args) {
    if (parser->panic || parser->aborted) {
        return;
    }

    parser->panic = true;

    // Where it is: the token, or for the lexer's own errors (whose token
    // holds the message) the text it was reading.
    const char *at = token->chars;
    int length = token->length;
    if (token->type == TOKEN_ERROR) {
        at = parser->lexer->source;
        length = (int)(parser->lexer->current - parser->lexer->source);
    }
    bool inSource = at >= parser->source && at + length <= parser->sourceEnd;
    parser->vm->errorOffset = inSource ? (int)(at - parser->source) : -1;
    parser->vm->errorLength = inSource ? length : 0;

    char buffer[512];
    length = vsnprintf(buffer, sizeof(buffer), message, args);
    if (length < 0) {
        length = 0;
    } else if (length >= (int)sizeof(buffer)) {
        length = (int)sizeof(buffer) - 1;
    }

    switch (token->type) {
        case TOKEN_EOF: {
            snprintf(buffer + length, sizeof(buffer) - length, " near end.");
            break;
        }
        case TOKEN_ERROR: {
            // The lexer's message is complete.
            break;
        }
        default: {
            snprintf(buffer + length, sizeof(buffer) - length, " near '%.*s'.", token->length, token->chars);
            break;
        }
    }

    parser->vm->config.error(parser->vm, NOX_ERROR_SYNTAX, parser->chunk, token->line, buffer);
    parser->vm->errorOffset = -1;
    parser->vm->errorLength = 0;

    parser->hadError = true;
}

static void syntaxErrorAtCurrent(Parser *parser, const char *message, ...) {
    va_list args;
    va_start(args, message);
    syntaxErrorAtV(parser, &parser->current, message, args);
    va_end(args);
}

static void syntaxError(Parser *parser, const char *message, ...) {
    va_list args;
    va_start(args, message);
    syntaxErrorAtV(parser, &parser->previous, message, args);
    va_end(args);
}

// Gives up on the source: reports [message] and skips to the end, so every
// recursive rule finds the end and returns.
static void abortParse(Parser *parser, const char *message) {
    syntaxErrorAtCurrent(parser, "%s", message);
    parser->aborted = true;
    parser->lexer->current += strlen(parser->lexer->current);
    parser->current.type = TOKEN_EOF;
    parser->current.chars = parser->lexer->current;
    parser->current.length = 0;
}

// Enters [levels] of nesting. Too deep: reports it once and gives up.
static bool enterNesting(Parser *parser, int levels) {
    parser->nesting += levels;
    if (parser->nesting <= NOX_MAX_NESTING || parser->aborted) {
        return !parser->aborted;
    }

    abortParse(parser, "Too much nesting");
    return false;
}

static void leaveNesting(Parser *parser, int levels) {
    parser->nesting -= levels;
}

static void advance(Parser *parser) {
    parser->previous = parser->current;

    for (;;) {
        parser->current = noxLexToken(parser->lexer);
        if (parser->limit != NULL && parser->current.chars > parser->limit) {
            parser->current.type = TOKEN_EOF;
            parser->current.length = 0;
        }
        if (parser->current.type != TOKEN_ERROR) {
            break;
        }

        syntaxErrorAtCurrent(parser, "%s", parser->current.chars);
    }

    // The allocator failed and compiling goes on on the VM's reserve (see
    // memory.c): stop before that runs out too.
    if (parser->vm->memoryFailed && !parser->aborted) {
        abortParse(parser, "Out of memory");
    }
}

static void synchronize(Parser *parser) {
    parser->panic = false;

    while (parser->current.type != TOKEN_EOF) {
        if (parser->previous.type == TOKEN_SEMICOLON) {
            return;
        }

        switch (parser->current.type) {
            case TOKEN_FUN:
            case TOKEN_CLASS:
            case TOKEN_VAR:
            case TOKEN_DEF:
            case TOKEN_IF:
            case TOKEN_FOR:
            case TOKEN_RETURN:
            case TOKEN_BREAK:
            case TOKEN_CONTINUE:
            case TOKEN_MATCH:
            case TOKEN_IMPORT:
            case TOKEN_DEFER:
            case TOKEN_TRY: {
                return;
            }
            default: {
                // Do nothing.
                ;
            }
        }

        advance(parser);
    }
}

static bool check(Parser *parser, TokenType type) {
    return parser->current.type == type;
}

static void consume(Parser *parser, TokenType type, const char *message) {
    if (check(parser, type)) {
        advance(parser);
        return;
    }

    syntaxErrorAtCurrent(parser, message);
}

static bool match(Parser *parser, TokenType type) {
    if (!check(parser, type)) {
        return false;
    }

    advance(parser);

    return true;
}

/* Compiler */

static void emitByteAtLine(Compiler *compiler, uint8_t byte, int line) {
    noxWriteChunk(compiler->vm, &compiler->function->chunk, byte, line);
}

static void emitByte(Compiler *compiler, uint8_t byte) {
    emitByteAtLine(compiler, byte, compiler->parser->previous.line);
}

// How many values each instruction pushes (positive) or pops (negative),
// from the list in chunk.h.
static const int stackEffects[] = {
#define X(name, effect) effect,
    NOX_OPCODES(X)
#undef X
};

static void adjustSlots(Compiler *compiler, int delta) {
    compiler->slotCount += delta;
    if (compiler->slotCount > compiler->function->maxSlots) {
        compiler->function->maxSlots = compiler->slotCount;
    }
}

static void emitOpAtLine(Compiler *compiler, OpCode op, int line) {
    emitByteAtLine(compiler, (uint8_t)op, line);
    adjustSlots(compiler, stackEffects[op]);
}

static void emitOp(Compiler *compiler, OpCode op) {
    emitOpAtLine(compiler, op, compiler->parser->previous.line);
}
// Under nox_set_debug, marks that [event] (NOX_HOOK_...) happens here, for
// the hook of nox_set_hook.
static void emitHook(Compiler *compiler, int event, int line) {
    if (compiler->vm->debugMarks) {
        emitOpAtLine(compiler, OP_HOOK, line);
        emitByteAtLine(compiler, (uint8_t)event, line);
    }
    // A profile counts how often the lines run: those of statements, and
    // the heads of functions (not the top level's, which has none).
    bool runs = event == NOX_HOOK_LINE || (event == NOX_HOOK_CALL && compiler->enclosing != NULL);
    if (compiler->vm->profile != NULL && runs) {
        noxProfileLine(compiler->vm, compiler->function->module->chars, line);
    }
}
// What is at [line] is about to run: a statement, or a loop going around.
static void emitLine(Compiler *compiler, int line) {
    emitHook(compiler, NOX_HOOK_LINE, line);
}
// The return instruction; the value is on the stack.
static void emitReturnOp(Compiler *compiler) {
    emitHook(compiler, NOX_HOOK_RETURN, compiler->parser->previous.line);
    emitOp(compiler, OP_RETURN);
    compiler->lastReturn = compiler->function->chunk.code.count;
}

static void emitShort(Compiler *compiler, uint16_t value) {
    emitByte(compiler, (value >> 8) & 0xff);
    emitByte(compiler, value & 0xff);
}

static uint16_t makeConstant(Compiler *compiler, Value value) {
    noxPush(compiler->vm, value);  // Growing the constant array may collect.
    int constant = noxAddConstant(compiler->vm, &compiler->function->chunk, value);
    noxPop(compiler->vm);

    if (constant > UINT16_MAX) {
        syntaxError(compiler->parser, "Too many constants in chunk");
        return 0;
    }

    return (uint16_t)constant;
}

static uint16_t makeIdentifierConstant(Compiler *compiler, Token *identifier) {
    return makeConstant(compiler, OBJ_VAL(noxCopyString(compiler->vm, identifier->chars, identifier->length)));
}

// The slot of a global variable, resolved now so the VM can index it.
static uint16_t globalSlot(Compiler *compiler, Token *identifier) {
    ObjString *name = noxCopyString(compiler->vm, identifier->chars, identifier->length);
    int slot = noxGlobalSlot(compiler->vm, name);
    if (slot > UINT16_MAX) {
        syntaxError(compiler->parser, "Too many global variables");
        return 0;
    }
    return (uint16_t)slot;
}

static void emitConstant(Compiler *compiler, Value value) {
    // Add the constant before emitting: until it is in the chunk, nothing
    // keeps a freshly created object alive, and emitting may collect.
    uint16_t constant = makeConstant(compiler, value);
    compiler->lastConstant = compiler->function->chunk.code.count;
    emitOp(compiler, OP_CONSTANT);
    emitShort(compiler, constant);
}

static int emitJump(Compiler *compiler, uint8_t instruction) {
    emitOp(compiler, (OpCode)instruction);
    emitByte(compiler, 0xff);
    emitByte(compiler, 0xff);
    return compiler->function->chunk.code.count - 2;
}

static void patchJump(Compiler *compiler, int offset) {
    // -2 to adjust for the bytecode for the jump offset itself.
    int jump = compiler->function->chunk.code.count - offset - 2;

    if (jump > UINT16_MAX) {
        syntaxError(compiler->parser, "Too much code to jump over");
    }

    compiler->function->chunk.code.values[offset] = (jump >> 8) & 0xff;
    compiler->function->chunk.code.values[offset + 1] = jump & 0xff;

    // The next instruction is a jump target: it cannot be fused into the
    // one before it.
    compiler->jumpTarget = compiler->function->chunk.code.count;
}

// Whether the code so far ends with an OP_CONSTANT of a number that starts at
// [offset], and nothing jumps to after it: the value on top of the stack is
// then that constant whichever way the code got there.
static bool endsWithNumber(Compiler *compiler, int offset, Number *number) {
    Chunk *chunk = &compiler->function->chunk;
    if (NOX_NO_OPTIMIZE) {
        return false;  // Nothing is folded.
    }
    // The instruction may have been made into another since (OP_ADD_CONST).
    if (offset < 0 || offset != compiler->lastConstant || chunk->code.count != offset + 3 ||
        chunk->code.values[offset] != OP_CONSTANT || compiler->jumpTarget == chunk->code.count) {
        return false;
    }
    int constant = (chunk->code.values[offset + 1] << 8) | chunk->code.values[offset + 2];
    if (!IS_NUMBER(chunk->constants.values[constant])) {
        return false;
    }
    *number = AS_NUMBER(chunk->constants.values[constant]);
    return true;
}

// Takes back the code from [offset] on, [pushed] constants and nothing else,
// and emits the constant [number] in its place: what that code and the
// operator after it would have computed.
static void foldInto(Compiler *compiler, int offset, int pushed, Number number, int line) {
    Chunk *chunk = &compiler->function->chunk;

    // The code is [pushed] OP_CONSTANTs. Their constants go too, when they
    // are the last of the chunk (they are, unless one was a name before).
    for (int i = pushed - 1; i >= 0; i--) {
        int constant = (chunk->code.values[offset + i * 3 + 1] << 8) | chunk->code.values[offset + i * 3 + 2];
        if (constant == chunk->constants.count - 1) {
            chunk->constants.count--;
        }
    }
    noxTruncateChunk(chunk, offset);
    adjustSlots(compiler, -pushed);

    uint16_t constant = makeConstant(compiler, NUMBER_VAL(number));
    compiler->lastConstant = chunk->code.count;
    emitOpAtLine(compiler, OP_CONSTANT, line);
    emitByteAtLine(compiler, (constant >> 8) & 0xff, line);
    emitByteAtLine(compiler, constant & 0xff, line);
}

// `1 + 2`, with both operands number constants ([leftStart] is where the
// left one starts, or -1 if it is not one), becomes the constant 3. Only
// for + - * and /, which are the arithmetic of C on any two numbers and
// cannot fail; a result that is not a finite number is left to the VM.
static bool foldBinary(Compiler *compiler, OpCode op, int line, int leftStart, int rightStart) {
    Chunk *chunk = &compiler->function->chunk;
    Number left, right, result;
    if (leftStart < 0 || rightStart != leftStart + 3 || !endsWithNumber(compiler, rightStart, &right)) {
        return false;
    }
    left = AS_NUMBER(chunk->constants.values[(chunk->code.values[leftStart + 1] << 8) | chunk->code.values[leftStart + 2]]);

    switch (op) {
        case OP_ADD:      result = left + right; break;
        case OP_SUBTRACT: result = left - right; break;
        case OP_MULTIPLY: result = left * right; break;
        case OP_DIVIDE:   result = left / right; break;
        default:          return false;
    }
    if (result != result || result - result != 0) {
        return false;
    }

    foldInto(compiler, leftStart, 2, result, line);
    return true;
}

// Emits a binary operator whose right operand was compiled from [rightStart]
// on. If that operand is a single number constant, the constant instruction
// becomes the operator itself, with the constant as its operand.
static void emitBinaryOp(Compiler *compiler, OpCode op, int line, int rightStart) {
    Chunk *chunk = &compiler->function->chunk;
    OpCode fused;
    switch (op) {
        case OP_ADD:           fused = OP_ADD_CONST; break;
        case OP_SUBTRACT:      fused = OP_SUBTRACT_CONST; break;
        case OP_MULTIPLY:      fused = OP_MULTIPLY_CONST; break;
        case OP_LESS:          fused = OP_LESS_CONST; break;
        case OP_LESS_EQUAL:    fused = OP_LESS_EQUAL_CONST; break;
        case OP_GREATER:       fused = OP_GREATER_CONST; break;
        case OP_GREATER_EQUAL: fused = OP_GREATER_EQUAL_CONST; break;
        default:
            emitOpAtLine(compiler, op, line);
            return;
    }

    // An instruction that starts the operand and is all of it.
    if (!NOX_NO_OPTIMIZE && rightStart >= 0 && chunk->code.count == rightStart + 3 && chunk->code.values[rightStart] == OP_CONSTANT) {
        int constant = (chunk->code.values[rightStart + 1] << 8) | chunk->code.values[rightStart + 2];
        if (IS_NUMBER(chunk->constants.values[constant])) {
            chunk->code.values[rightStart] = (uint8_t)fused;
            // Errors are reported at the operator, as without the fusion.
            noxSetChunkLine(compiler->vm, chunk, rightStart, line);
            adjustSlots(compiler, -1);  // The constant is no longer pushed.
            return;
        }
    }

    emitOpAtLine(compiler, op, line);
}

// Emits the OP_POP that discards an expression statement's value. An
// assignment right before it (`x = e;`) pops the value itself instead.
static void emitDiscard(Compiler *compiler) {
    Chunk *chunk = &compiler->function->chunk;
    int offset = compiler->lastSet;

    if (!NOX_NO_OPTIMIZE && offset >= 0 && compiler->jumpTarget != chunk->code.count) {
        OpCode op = (OpCode)chunk->code.values[offset];
        int size = op == OP_SET_GLOBAL ? 3 : 2;
        if (offset + size == chunk->code.count) {
            OpCode fused = op == OP_SET_LOCAL ? OP_SET_LOCAL_POP : op == OP_SET_UPVALUE ? OP_SET_UPVALUE_POP : OP_SET_GLOBAL_POP;
            chunk->code.values[offset] = (uint8_t)fused;
            adjustSlots(compiler, -1);
            compiler->lastSet = -1;
            return;
        }
    }

    emitOp(compiler, OP_POP);
}

static void emitLoop(Compiler *compiler, int loopStart) {
    emitOp(compiler, OP_LOOP);

    int offset = compiler->function->chunk.code.count - loopStart + 2;

    if (offset > UINT16_MAX) {
        syntaxError(compiler->parser, "Too much code to loop back");
    }

    emitByte(compiler, (offset >> 8) & 0xff);
    emitByte(compiler, offset & 0xff);
}

// Leaves the handlers from the innermost down to the one numbered [depth]
// behind, for code that jumps or returns out of them: each is ended, and
// the block of a defer is run. Whatever is on the stack stays there. The
// compiler keeps tracking them, since the code that follows is still inside.
static void leaveHandlers(Compiler *compiler, int depth) {
    for (int i = compiler->tryDepth - 1; i >= depth; i--) {
        emitOp(compiler, OP_END_TRY);
        if (compiler->handlers[i].isDefer) {
            emitOp(compiler, OP_GET_LOCAL);
            emitByte(compiler, (uint8_t)compiler->handlers[i].slot);
            emitOp(compiler, OP_CALL);
            emitByte(compiler, 0);
            emitOp(compiler, OP_POP);
        }
    }
}

// The same before a return, with the value on the stack. The VM drops the
// handlers of a function that returns by itself, so nothing is needed until
// there is a defer; then every handler inside the outermost defer is ended
// in turn, for an error in one deferred block to still run the others.
static void leaveHandlersToReturn(Compiler *compiler) {
    for (int i = 0; i < compiler->tryDepth; i++) {
        if (compiler->handlers[i].isDefer) {
            leaveHandlers(compiler, i);
            return;
        }
    }
}

static void emitReturn(Compiler *compiler) {
    if (compiler->isInit) {
        emitOp(compiler, OP_GET_LOCAL);  // self, the first parameter.
        emitByte(compiler, 1);
    } else {
        emitOp(compiler, OP_NIL);
    }
    leaveHandlersToReturn(compiler);
    emitReturnOp(compiler);
}

static void initCompiler(VM *vm, Parser *parser, Compiler *compiler, ObjString *identifier) {
    compiler->parser = parser;
    compiler->vm = vm;
    compiler->enclosing = compiler->vm->compiler;
    compiler->function = NULL;
    compiler->localCount = 0;
    compiler->scopeDepth = 0;
    compiler->slotCount = 1;  // Slot zero holds the function being called.
    compiler->storeEnd = NULL;
    compiler->storeSlot = 0;
    compiler->stored = false;
    compiler->loop = NULL;
    compiler->lastSet = -1;
    compiler->lastConstant = -1;
    compiler->jumpTarget = -1;
    compiler->lastReturn = -1;
    compiler->tryDepth = 0;
    compiler->isDefer = false;
    compiler->bodyStart = false;
    compiler->isInit = false;
    compiler->classId = -1;

    // Link the compiler in first, so the GC can find the function as soon as
    // it exists, and keep the name alive while the function is allocated.
    compiler->vm->compiler = compiler;
    noxPush(vm, OBJ_VAL(identifier));
    compiler->function = noxNewFunction(vm, identifier);
    noxPop(vm);
    compiler->function->topLevel = compiler->enclosing == NULL;
    if (compiler->enclosing != NULL) {
        compiler->function->module = compiler->enclosing->function->module;
        compiler->function->inModule = compiler->enclosing->function->inModule;
        noxBarrierObject(vm, compiler->function->module);
    }

    Local *local = &compiler->locals[compiler->localCount++];
    local->depth = 0;
    local->isUpvalue = false;
    local->info = -1;
    local->isConstant = false;
    local->isUsed = false;
    local->isReported = false;
    local->import = -1;
    local->name = -1;
    local->identifier.chars = "";
    local->identifier.length = 0;
}

// Ends the defers written in the scopes deeper than [depth], last one first.
// When the end of the scope cannot be reached, because the code before it
// returned, only the handlers are written.
//
//          OP_END_TRY
//          <call the block>
//          OP_JUMP end
// handler: <call the block>     (the error is on the stack)
//          OP_RAISE
//     end:
static void closeDefers(Compiler *compiler, int depth, bool reachable) {
    while (compiler->tryDepth > 0) {
        Handler *handler = &compiler->handlers[compiler->tryDepth - 1];
        if (!handler->isDefer || handler->scopeDepth <= depth) {
            break;
        }
        int endJump = -1;
        if (reachable) {
            leaveHandlers(compiler, compiler->tryDepth - 1);
            endJump = emitJump(compiler, OP_JUMP);
        }
        compiler->tryDepth--;

        patchJump(compiler, handler->handlerJump);
        int slotCount = compiler->slotCount;
        compiler->slotCount = handler->slot + 1;
        adjustSlots(compiler, 1);  // The VM pushes the error.
        emitOp(compiler, OP_GET_LOCAL);
        emitByte(compiler, (uint8_t)handler->slot);
        emitOp(compiler, OP_CALL);
        emitByte(compiler, 0);
        emitOp(compiler, OP_POP);
        emitOp(compiler, OP_RAISE);
        compiler->slotCount = slotCount;

        if (reachable) {
            patchJump(compiler, endJump);
        }
    }
}

// Where a token is, for a check.
static CheckPlace placeOf(Parser *parser, Token *token) {
    CheckPlace place;
    place.line = token->line;
    bool inSource = token->type != TOKEN_ERROR && token->chars >= parser->source && token->chars + token->length <= parser->sourceEnd;
    place.offset = inSource ? (int)(token->chars - parser->source) : -1;
    place.length = inSource ? token->length : 0;
    return place;
}

// Tells a check that a variable goes out of scope here, and about it if
// it is unused. A name that starts with an underscore says it is meant to
// be.
static void checkUnused(Compiler *compiler, Local *local) {
    if (compiler->vm->check == NULL) {
        return;
    }
    Parser *parser = compiler->parser;
    // Its scope ends after what was just read (a brace), or at the end.
    Token *last = &parser->previous;
    bool inSource = last->chars >= parser->source && last->chars + last->length <= parser->sourceEnd;
    noxCheckScopeEnd(compiler->vm, local->name,
                     (int)((inSource ? last->chars + last->length : parser->sourceEnd) - parser->source));
    if (local->isUsed || !local->isReported || compiler->parser->hadError ||
        local->identifier.chars[0] == '_') {
        return;
    }
    noxCheckWarn(compiler->vm, placeOf(compiler->parser, &local->identifier), "'%.*s' is never used.", local->identifier.length, local->identifier.chars);
}

// The variable a declaration has just made is one a check reports if
// nothing uses it. (A parameter or a loop variable is not: its place is
// what gives it its value.)
static void reportIfUnused(Compiler *compiler) {
    if (compiler->scopeDepth > 0 && compiler->localCount > 0) {
        compiler->locals[compiler->localCount - 1].isReported = true;
    }
}

static ObjFunction *closeCompiler(Compiler *compiler) {
    ObjFunction *function = compiler->function;

    // Returning nil, unless the function ends with a return of its own
    // that nothing jumps past.
    int end = function->chunk.code.count;
    bool reachable = compiler->lastReturn != end || compiler->jumpTarget == end;
    // The defers of the function's own block end here.
    closeDefers(compiler, 0, reachable);
    if (reachable) {
        emitReturn(compiler);
    }

    // The variables still in scope live to the end of the function.
    for (int i = 0; i < compiler->localCount; i++) {
        if (compiler->locals[i].info >= 0) {
            function->chunk.locals[compiler->locals[i].info].end = function->chunk.code.count;
        }
        checkUnused(compiler, &compiler->locals[i]);
    }

#ifdef DEBUG_PRINT_CODE
    if (!compiler->parser->hadError) {
        noxDisassembleChunk(compiler->vm, &function->chunk, function->identifier->chars);
    }
#endif
#ifdef NOX_ASSERTS
    // Every function compiled in a test build is checked; the fuzzers
    // compile scripts no one wrote.
    if (!compiler->parser->hadError) {
        char why[160] = "";
        if (!noxVerifyStack(function, why, sizeof(why))) {
            fprintf(stderr, "Stack check failed in %s: %s\n", function->identifier != NULL ? function->identifier->chars : "?", why);
            noxAssertFailed("the stack of the compiled code is sound", __FILE__, __LINE__);
        }
    }
#endif

    compiler->vm->compiler = compiler->vm->compiler->enclosing;
    return function;
}

static bool identifiersEqual(Token *a, Token *b) {
    if (a->length != b->length) {
        return false;
    }

    return memcmp(a->chars, b->chars, a->length) == 0;
}

static void openScope(Compiler *compiler) {
    compiler->scopeDepth++;
}

static void closeScope(Compiler *compiler) {
    compiler->scopeDepth--;
    closeDefers(compiler, compiler->scopeDepth, true);

    while (compiler->localCount > 0 && compiler->locals[compiler->localCount - 1].depth > compiler->scopeDepth) {
        if (compiler->locals[compiler->localCount - 1].info >= 0) {
            Chunk *chunk = &compiler->function->chunk;
            chunk->locals[compiler->locals[compiler->localCount - 1].info].end = chunk->code.count;
        }
        checkUnused(compiler, &compiler->locals[compiler->localCount - 1]);
        if (compiler->locals[compiler->localCount - 1].isUpvalue) {
            emitOp(compiler, OP_CLOSE_UPVALUE);
        } else {
            emitOp(compiler, OP_POP);
        }
        compiler->localCount--;
    }
}

/* Compiler -> Expressions */

// Consumes a compound assignment operator such as `+=` and returns the opcode
// of its arithmetic, or -1 (consuming nothing) when the next token is not one.
static int matchCompoundAssign(Parser *parser) {
    int op;
    switch (parser->current.type) {
        case TOKEN_PLUS_EQUAL:
            op = OP_ADD;
            break;
        case TOKEN_MINUS_EQUAL:
            op = OP_SUBTRACT;
            break;
        case TOKEN_STAR_EQUAL:
            op = OP_MULTIPLY;
            break;
        case TOKEN_SLASH_EQUAL:
            op = OP_DIVIDE;
            break;
        case TOKEN_PERCENT_EQUAL:
            op = OP_MODULO;
            break;
        case TOKEN_BACKSLASH_EQUAL:
            op = OP_INT_DIVIDE;
            break;
        case TOKEN_STAR_STAR_EQUAL:
            op = OP_POWER;
            break;
        case TOKEN_DOT_DOT_EQUAL:
            op = OP_CONCAT;
            break;
        case TOKEN_AMP_EQUAL:
            op = OP_BIT_AND;
            break;
        case TOKEN_PIPE_EQUAL:
            op = OP_BIT_OR;
            break;
        case TOKEN_CARET_EQUAL:
            op = OP_BIT_XOR;
            break;
        case TOKEN_LESS_LESS_EQUAL:
            op = OP_SHIFT_LEFT;
            break;
        case TOKEN_GREATER_GREATER_EQUAL:
            op = OP_SHIFT_RIGHT;
            break;
        default:
            return -1;
    }
    advance(parser);
    return op;
}

static bool isCompoundAssign(Parser *parser) {
    switch (parser->current.type) {
        case TOKEN_PLUS_EQUAL:
        case TOKEN_MINUS_EQUAL:
        case TOKEN_STAR_EQUAL:
        case TOKEN_SLASH_EQUAL:
        case TOKEN_BACKSLASH_EQUAL:
        case TOKEN_PERCENT_EQUAL:
        case TOKEN_STAR_STAR_EQUAL:
        case TOKEN_DOT_DOT_EQUAL:
        case TOKEN_AMP_EQUAL:
        case TOKEN_PIPE_EQUAL:
        case TOKEN_CARET_EQUAL:
        case TOKEN_LESS_LESS_EQUAL:
        case TOKEN_GREATER_GREATER_EQUAL:
            return true;
        default:
            return false;
    }
}

static void parseInfix(Compiler *compiler, Precedence precedence, bool canAssign);
static bool isStoreTarget(Compiler *compiler);

static void parsePrecedence(Compiler *compiler, Precedence precedence) {
    if (!enterNesting(compiler->parser, 1)) {
        leaveNesting(compiler->parser, 1);
        return;
    }

    advance(compiler->parser);
    ParseFn prefixRule = getRule(compiler->parser->previous.type)->prefix;
    if (prefixRule == NULL) {
        syntaxError(compiler->parser, "Expect expression");
    } else {
        bool canAssign = precedence <= PREC_ASSIGNMENT;
        prefixRule(compiler, canAssign);
        parseInfix(compiler, precedence, canAssign);
    }

    leaveNesting(compiler->parser, 1);
}

// Continues an expression whose prefix part has already been compiled.
static void parseInfix(Compiler *compiler, Precedence precedence, bool canAssign) {
    while (precedence <= getRule(compiler->parser->current.type)->precedence) {
        advance(compiler->parser);
        ParseFn infixRule = getRule(compiler->parser->previous.type)->infix;
        infixRule(compiler, canAssign);
    }

    if (canAssign && !isStoreTarget(compiler) &&
        (match(compiler->parser, TOKEN_EQUAL) || matchCompoundAssign(compiler->parser) >= 0)) {
        syntaxError(compiler->parser, "Cannot resolve assignment");
    }
}

static void expression(Compiler *compiler) {
    parsePrecedence(compiler, PREC_ASSIGNMENT);
}

static void group(Compiler *compiler, bool canAssign) {
    expression(compiler);
    consume(compiler->parser, TOKEN_RIGHT_PAREN, "Expect right paren ')' after expression");
}

static void addLocal(Compiler *compiler, Token identifier) {
    if (compiler->localCount == UINT8_COUNT) {
        syntaxError(compiler->parser, "Too many variables are in scope");
        return;
    }

    Local *local = &compiler->locals[compiler->localCount++];
    local->depth = -1;
    local->isUpvalue = false;
    local->info = -1;
    local->isConstant = false;
    local->isUsed = false;
    local->isReported = false;
    local->import = -1;
    local->identifier = identifier;
    local->name = -1;
    if (compiler->vm->check != NULL) {
        CheckPlace place = placeOf(compiler->parser, &identifier);
        local->name = noxCheckName(compiler->vm, place, place);  // A declaration stands for itself.
    }
}

// Brings the newest local variable into scope: from here on its name
// resolves, and the debug information says which slot it has.
static void markLocalInitialized(Compiler *compiler, int index) {
    Local *local = &compiler->locals[index];
    local->depth = compiler->scopeDepth;

    if (local->identifier.length > 0 && !compiler->parser->hadError) {
        VM *vm = compiler->vm;
        Chunk *chunk = &compiler->function->chunk;
        ObjString *name = noxCopyString(vm, local->identifier.chars, local->identifier.length);
        noxPush(vm, OBJ_VAL(name));  // Growing the table may collect.
        local->info = noxAddLocalInfo(vm, chunk, name, index, chunk->code.count);
        noxPop(vm);
    }
}

static void markInitialized(Compiler *compiler) {
    markLocalInitialized(compiler, compiler->localCount - 1);
}

// Whether the target of a multiple assignment ends here, so that what was
// just parsed is what gets assigned to.
static bool isStoreTarget(Compiler *compiler) {
    return compiler->storeEnd != NULL && compiler->parser->current.chars == compiler->storeEnd;
}

// Pushes the value a multiple assignment has ready for the current target.
static void emitStoredValue(Compiler *compiler) {
    emitOp(compiler, OP_GET_LOCAL);
    emitByte(compiler, (uint8_t)compiler->storeSlot);
    compiler->stored = true;
}

static int addUpvalue(Compiler *compiler, uint8_t index, bool isLocal, bool isConstant, Token *identifier) {
    int upvalueCount = compiler->function->upvalueCount;

    for (int i = 0; i < upvalueCount; i++) {
        Upvalue *upvalue = &compiler->upvalues[i];
        if (upvalue->index == index && upvalue->isLocal == isLocal) {
            return i;
        }
    }

    if (upvalueCount == UINT8_COUNT) {
        syntaxError(compiler->parser, "Too many variables are in scope");
        return 0;
    }

    compiler->upvalues[upvalueCount].isLocal = isLocal;
    compiler->upvalues[upvalueCount].index = index;
    compiler->upvalues[upvalueCount].isConstant = isConstant;

    // Its name, for error messages and the disassembler.
    VM *vm = compiler->vm;
    ObjString *name = noxCopyString(vm, identifier->chars, identifier->length);
    noxPush(vm, OBJ_VAL(name));  // Growing the array may collect.
    noxWriteValueArray(vm, &compiler->function->chunk.upvalueNames, OBJ_VAL(name));
    noxPop(vm);

    return compiler->function->upvalueCount++;
}

static int resolveLocal(Compiler *compiler, Token *identifier) {
    for (int i = compiler->localCount - 1; i >= 0; i--) {
        Local *local = &compiler->locals[i];
        if (identifiersEqual(identifier, &local->identifier)) {
            if (local->depth == -1) {
                syntaxError(compiler->parser, "Cannot resolve variable");
            }
            local->isUsed = true;
            return i;
        }
    }

    return -1;
}

static int resolveUpvalue(Compiler *compiler, Token *identifier) {
    if (compiler->enclosing == NULL) {
        return -1;
    }

    int local = resolveLocal(compiler->enclosing, identifier);
    if (local != -1) {
        compiler->enclosing->locals[local].isUpvalue = true;
        return addUpvalue(compiler, (uint8_t)local, true, compiler->enclosing->locals[local].isConstant, identifier);
    }

    int upvalue = resolveUpvalue(compiler->enclosing, identifier);
    if (upvalue != -1) {
        return addUpvalue(compiler, (uint8_t)upvalue, false, compiler->enclosing->upvalues[upvalue].isConstant,
                          identifier);
    }

    return -1;
}

static bool isKeyword(Token token);
static int argumentsAhead(Token open, Lexer lexer, int *defaults);

// For a check: the local variable [name] is, of this function or of one
// around it, found the way the variable itself is; NULL for a global.
static Local *localNamed(Compiler *compiler, Token *name) {
    for (Compiler *at = compiler; at != NULL; at = at->enclosing) {
        for (int i = at->localCount - 1; i >= 0; i--) {
            if (identifiersEqual(name, &at->locals[i].identifier)) {
                return &at->locals[i];
            }
        }
    }
    return NULL;
}

// For a check: where it is kept which module an import bound the variable
// [name] to. NULL for a variable that is neither a local of some function
// around nor a global.
static int *importOf(Compiler *compiler, Token *name, int global) {
    Local *local = localNamed(compiler, name);
    if (local != NULL) {
        return &local->import;
    }
    return global >= 0 ? noxCheckGlobalImport(compiler->vm, global) : NULL;
}

// Tells a check what the use of the variable [name] that is being compiled
// says: `name.field` of a module is a field the module should have.
static void checkUse(Compiler *compiler, Token *name, int global, bool assigned) {
    Parser *parser = compiler->parser;
    CheckPlace place = placeOf(parser, name);
    if (global >= 0) {
        noxCheckGlobalUse(compiler->vm, global, place);
        noxCheckGlobalName(compiler->vm, global, place);
    } else {
        Local *local = localNamed(compiler, name);
        if (local != NULL) {
            noxCheckName(compiler->vm, place, placeOf(parser, &local->identifier));
        }
    }

    int *import = importOf(compiler, name, global);
    if (import == NULL || *import < 0) {
        return;
    }
    if (assigned) {
        *import = -1;  // It is some other value from here on.
        return;
    }
    if (!check(parser, TOKEN_DOT)) {
        return;
    }

    Lexer lexer = *parser->lexer;
    Token field = noxLexToken(&lexer);
    Token after = noxLexToken(&lexer);
    if (field.type == TOKEN_IDENTIFIER || isKeyword(field)) {
        noxCheckMember(compiler->vm, *import, field.chars, field.length, placeOf(parser, &field), after.type == TOKEN_EQUAL,
                       argumentsAhead(after, lexer, NULL));
    }
}

// For a check: `self.name` or `self->name(...)` in a method, where self is
// its first parameter, names a field or a function its class should have.
static void checkSelfUse(Compiler *compiler, int slot) {
    Parser *parser = compiler->parser;
    if (slot != 1 || compiler->classId < 0 || compiler->function->arity < 1 ||
        (!check(parser, TOKEN_DOT) && !check(parser, TOKEN_ARROW))) {
        return;
    }
    Lexer lexer = *parser->lexer;
    Token field = noxLexToken(&lexer);
    if (field.type == TOKEN_IDENTIFIER || isKeyword(field)) {
        // self->name(arguments) passes self ahead of them.
        // (The bracket is read before the lexer past it is handed on.)
        Token open = noxLexToken(&lexer);
        int args = check(parser, TOKEN_ARROW) ? argumentsAhead(open, lexer, NULL) : -1;
        noxCheckSelf(compiler->vm, compiler->classId, field.chars, field.length, placeOf(parser, &field), args < 0 ? -1 : args + 1);
    }
}

static void variableLiteral(Compiler *compiler, bool canAssign) {
    uint8_t getOp, setOp;
    bool isGlobal = false;
    bool isConstant;
    Token name = compiler->parser->previous;
    int arg = resolveLocal(compiler, &name);
    if (arg != -1) {
        getOp = OP_GET_LOCAL;
        setOp = OP_SET_LOCAL;
        isConstant = compiler->locals[arg].isConstant;
    } else if ((arg = resolveUpvalue(compiler, &name)) != -1) {
        getOp = OP_GET_UPVALUE;
        setOp = OP_SET_UPVALUE;
        isConstant = compiler->upvalues[arg].isConstant;
    } else {
        arg = globalSlot(compiler, &name);
        isGlobal = true;
        getOp = OP_GET_GLOBAL;
        setOp = OP_SET_GLOBAL;
        isConstant = compiler->vm->globalConstants.values[arg] != 0;
    }

    // An assignment to a constant is caught here, before anything runs.
    if (canAssign &&
        (isStoreTarget(compiler) || check(compiler->parser, TOKEN_EQUAL) || isCompoundAssign(compiler->parser))) {
        if (isConstant && isGlobal && compiler->vm->globalConstants.values[arg] < 0) {
            syntaxError(compiler->parser, "Cannot assign to '%.*s': it is built in", name.length, name.chars);
        } else if (isConstant) {
            syntaxError(compiler->parser, "Cannot assign to constant '%.*s'", name.length, name.chars);
        } else if (isGlobal) {
            compiler->vm->globalAssigned.values[arg] = 1;
        } else if (compiler->vm->check != NULL) {
            Local *local = localNamed(compiler, &name);
            if (local != NULL) {
                noxCheckLocalAssigned(compiler->vm, placeOf(compiler->parser, &local->identifier).offset);
            }
        }
    }
    if (compiler->vm->check != NULL && check(compiler->parser, TOKEN_LEFT_PAREN)) {
        Local *local = isGlobal ? NULL : localNamed(compiler, &name);
        noxCheckCall(compiler->vm, name.chars, name.length, placeOf(compiler->parser, &name), isGlobal ? arg : -1,
                     local != NULL ? placeOf(compiler->parser, &local->identifier).offset : -1,
                     argumentsAhead(compiler->parser->current, *compiler->parser->lexer, NULL));
    }
    if (compiler->vm->check != NULL) {
        checkUse(compiler, &name, isGlobal ? arg : -1,
                 canAssign && (isStoreTarget(compiler) || check(compiler->parser, TOKEN_EQUAL)));
        if (getOp == OP_GET_LOCAL) {
            checkSelfUse(compiler, arg);
        }
    }

    int compoundOp;
    if (canAssign && isStoreTarget(compiler)) {
        emitStoredValue(compiler);
        compiler->lastSet = compiler->function->chunk.code.count;
        emitOp(compiler, (OpCode)setOp);
    } else if (canAssign && match(compiler->parser, TOKEN_EQUAL)) {
        expression(compiler);
        compiler->lastSet = compiler->function->chunk.code.count;
        emitOp(compiler, (OpCode)setOp);
    } else if (canAssign && (compoundOp = matchCompoundAssign(compiler->parser)) >= 0) {
        // `x op= e` compiles to `x = x op (e)`; the target is read only once.
        int operatorLine = compiler->parser->previous.line;
        emitOp(compiler, (OpCode)getOp);
        if (isGlobal) {
            emitShort(compiler, (uint16_t)arg);
        } else {
            emitByte(compiler, (uint8_t)arg);
        }
        int rightStart = compiler->function->chunk.code.count;
        expression(compiler);
        emitBinaryOp(compiler, (OpCode)compoundOp, operatorLine, rightStart);
        compiler->lastSet = compiler->function->chunk.code.count;
        emitOp(compiler, (OpCode)setOp);
    } else {
        emitOp(compiler, (OpCode)getOp);
    }

    if (isGlobal) {
        emitShort(compiler, (uint16_t)arg);
    } else {
        emitByte(compiler, (uint8_t)arg);
    }
}

static void numberLiteral(Compiler *compiler, bool canAssign) {
    const char *chars = compiler->parser->previous.chars;
    int length = compiler->parser->previous.length;
    Number number = 0;

    if (length > 2 && chars[0] == '0' && (chars[1] == 'x' || chars[1] == 'X' || chars[1] == 'b' || chars[1] == 'B')) {
        // Hexadecimal or binary integer; underscores separate digits.
        int base = (chars[1] == 'x' || chars[1] == 'X') ? 16 : 2;

        for (int i = 2; i < length; i++) {
            char c = chars[i];

            if (c == '_') {
                continue;
            }

            int digit = c <= '9' ? c - '0' : (c | 0x20) - 'a' + 10;
            number = number * base + digit;
        }
    } else {
        // Copy the literal without its underscores for strtod.
        char buffer[128];
        int count = 0;

        for (int i = 0; i < length; i++) {
            if (chars[i] == '_') {
                continue;
            }

            if (count == (int)sizeof(buffer) - 1) {
                syntaxError(compiler->parser, "Number literal is too long");
                return;
            }

            buffer[count++] = chars[i];
        }

        buffer[count] = '\0';
        number = noxStringToNumber(buffer, NULL);
    }

    emitConstant(compiler, NUMBER_VAL(number));
}

static int hexDigit(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

static void writeUtf8(VM *vm, ByteArray *buffer, uint32_t point) {
    if (point < 0x80) {
        noxWriteByteArray(vm, buffer, (uint8_t)point);
    } else if (point < 0x800) {
        noxWriteByteArray(vm, buffer, (uint8_t)(0xC0 | (point >> 6)));
        noxWriteByteArray(vm, buffer, (uint8_t)(0x80 | (point & 0x3F)));
    } else if (point < 0x10000) {
        noxWriteByteArray(vm, buffer, (uint8_t)(0xE0 | (point >> 12)));
        noxWriteByteArray(vm, buffer, (uint8_t)(0x80 | ((point >> 6) & 0x3F)));
        noxWriteByteArray(vm, buffer, (uint8_t)(0x80 | (point & 0x3F)));
    } else {
        noxWriteByteArray(vm, buffer, (uint8_t)(0xF0 | (point >> 18)));
        noxWriteByteArray(vm, buffer, (uint8_t)(0x80 | ((point >> 12) & 0x3F)));
        noxWriteByteArray(vm, buffer, (uint8_t)(0x80 | ((point >> 6) & 0x3F)));
        noxWriteByteArray(vm, buffer, (uint8_t)(0x80 | (point & 0x3F)));
    }
}

// The text of a string token with its escapes resolved. The token starts with
// a quote, or with the right paren that ended an interpolation, and ends with
// a quote, or with the "%(" that starts one.
static ObjString *stringPart(Compiler *compiler, Token token) {
    ByteArray buffer;
    noxInitByteArray(&buffer);

    int end = token.length - (token.type == TOKEN_INTERPOLATION ? 2 : 1);

    for (int i = 1; i < end; i++) {
        char c = token.chars[i];

        if (c == '\\') {
            switch (token.chars[++i]) {
                case '"':
                    noxWriteByteArray(compiler->vm, &buffer, '"');
                    break;
                case '\\':
                    noxWriteByteArray(compiler->vm, &buffer, '\\');
                    break;
                case '%':
                    noxWriteByteArray(compiler->vm, &buffer, '%');
                    break;
                case 'n':
                    noxWriteByteArray(compiler->vm, &buffer, '\n');
                    break;
                case 't':
                    noxWriteByteArray(compiler->vm, &buffer, '\t');
                    break;
                case 'r':
                    noxWriteByteArray(compiler->vm, &buffer, '\r');
                    break;
                case '0':
                    noxWriteByteArray(compiler->vm, &buffer, '\0');
                    break;
                case 'x': {
                    // \xNN: one byte, two hex digits.
                    int high = i + 2 < end ? hexDigit(token.chars[i + 1]) : -1;
                    int low = i + 2 < end ? hexDigit(token.chars[i + 2]) : -1;
                    if (high < 0 || low < 0) {
                        syntaxError(compiler->parser, "Expect two hex digits after '\\x'");
                        break;
                    }
                    noxWriteByteArray(compiler->vm, &buffer, (uint8_t)(high * 16 + low));
                    i += 2;
                    break;
                }
                case 'u': {
                    // \u{N...}: a Unicode code point, written out as UTF-8.
                    int at = i + 1;
                    uint32_t point = 0;
                    int digits = 0;
                    if (at < end && token.chars[at] == '{') {
                        at++;
                        while (at < end && hexDigit(token.chars[at]) >= 0 && digits < 7) {
                            point = point * 16 + (uint32_t)hexDigit(token.chars[at]);
                            at++;
                            digits++;
                        }
                    }
                    if (digits == 0 || digits > 6 || at >= end || token.chars[at] != '}') {
                        syntaxError(compiler->parser, "Expect a code point in braces after '\\u', like '\\u{1F600}'");
                        break;
                    }
                    if (point > 0x10FFFF || (point >= 0xD800 && point <= 0xDFFF)) {
                        syntaxError(compiler->parser, "Invalid Unicode code point");
                        break;
                    }
                    writeUtf8(compiler->vm, &buffer, point);
                    i = at;
                    break;
                }
                default:
                    syntaxError(compiler->parser, "Unexpected escape character");
                    break;
            }
        } else {
            noxWriteByteArray(compiler->vm, &buffer, c);
        }
    }

    ObjString *string = noxCopyString(compiler->vm, (char *)buffer.values, buffer.count);
    noxFreeByteArray(compiler->vm, &buffer);

    return string;
}

// Whether the string token that should start an expression is instead the
// rest of a string after an interpolation, as in "%()" or "%(1 + )".
static bool isMissingExpression(Compiler *compiler) {
    if (compiler->parser->previous.chars[0] == ')') {
        syntaxError(compiler->parser, "Expect expression");
        return true;
    }
    return false;
}

static void stringLiteral(Compiler *compiler, bool canAssign) {
    if (isMissingExpression(compiler)) {
        return;
    }

    emitConstant(compiler, OBJ_VAL(stringPart(compiler, compiler->parser->previous)));
}

// The format after the colon of an interpolated value, "%(price:8.2)":
//
//     format -> "-"? "0"? width? ( "." precision )? ;
//
// The value is padded with spaces to the width, before it or with "-" after
// it; "0" pads a number with zeros instead, and the precision is the number
// of decimals a number is written with. The lexer has cut the format into
// ordinary tokens (a minus, a number, a dot), so it is read from the source
// between the colon and the paren that ends the interpolation.
static void format(Compiler *compiler, int line) {
    Parser *parser = compiler->parser;
    const char *start = parser->previous.chars + parser->previous.length;

    while (!check(parser, TOKEN_EOF) && !check(parser, TOKEN_SEMICOLON) &&
           !((check(parser, TOKEN_STRING) || check(parser, TOKEN_INTERPOLATION)) && parser->current.chars[0] == ')')) {
        advance(parser);
    }
    const char *end = parser->current.chars;

    while (start < end && (*start == ' ' || *start == '\t')) start++;
    while (end > start && (end[-1] == ' ' || end[-1] == '\t')) end--;

    int flags = 0;
    int width = 0;
    int precision = 0;
    const char *c = start;
    if (c < end && *c == '-') {
        flags |= NOX_FORMAT_LEFT;
        c++;
    }
    if (c + 1 < end && *c == '0' && c[1] >= '0' && c[1] <= '9') {
        flags |= NOX_FORMAT_ZERO;
        c++;
    }
    while (c < end && *c >= '0' && *c <= '9' && width <= NOX_FORMAT_MAX_WIDTH) {
        width = width * 10 + (*c++ - '0');
    }
    if (c < end && *c == '.') {
        const char *digits = ++c;
        flags |= NOX_FORMAT_PRECISION;
        while (c < end && *c >= '0' && *c <= '9' && precision <= NOX_FORMAT_MAX_PRECISION) {
            precision = precision * 10 + (*c++ - '0');
        }
        if (c == digits) {
            c = NULL;  // A dot with no number after it.
        }
    }

    if (start == end) {
        syntaxError(parser, "Expect a format after ':', like \"%%(value:8.2)\"");
    } else if (c != end || ((flags & NOX_FORMAT_LEFT) && (flags & NOX_FORMAT_ZERO))) {
        syntaxError(parser, "A format is a width, a '.' with a number of decimals, or both, like \"%%(value:8.2)\"");
    } else if (width > NOX_FORMAT_MAX_WIDTH) {
        syntaxError(parser, "The width of a format can be at most %d", NOX_FORMAT_MAX_WIDTH);
    } else if (precision > NOX_FORMAT_MAX_PRECISION) {
        syntaxError(parser, "A format can ask for at most %d decimals", NOX_FORMAT_MAX_PRECISION);
    }

    emitOpAtLine(compiler, OP_FORMAT, line);
    emitByteAtLine(compiler, (uint8_t)flags, line);
    emitByteAtLine(compiler, (uint8_t)width, line);
    emitByteAtLine(compiler, (uint8_t)precision, line);
}

// A string with interpolated expressions, "a %(b) c", compiles to the
// concatenation "a " .. str(b) .. " c": unlike `..` itself, interpolation
// takes any value. Starting from the first piece of text, even an empty one,
// makes the result a string whatever the expressions are.
static void interpolation(Compiler *compiler, bool canAssign) {
    Parser *parser = compiler->parser;

    if (isMissingExpression(compiler)) {
        return;
    }

    emitConstant(compiler, OBJ_VAL(stringPart(compiler, parser->previous)));

    for (;;) {
        int line = parser->previous.line;

        expression(compiler);
        if (match(parser, TOKEN_COLON)) {
            format(compiler, line);
        } else {
            emitOpAtLine(compiler, OP_STRINGIFY, line);
        }
        emitOpAtLine(compiler, OP_CONCAT, line);

        // The lexer turns the closing paren into the rest of the string.
        if (!match(parser, TOKEN_INTERPOLATION) && !match(parser, TOKEN_STRING)) {
            syntaxErrorAtCurrent(parser, "Expect right paren ')' after interpolated expression");
            return;
        }

        // An empty piece of text, as the last one often is, adds nothing.
        ObjString *text = stringPart(compiler, parser->previous);
        if (text->length > 0) {
            emitConstant(compiler, OBJ_VAL(text));
            emitOpAtLine(compiler, OP_CONCAT, parser->previous.line);
        }

        if (parser->previous.type == TOKEN_STRING) {
            break;
        }
    }
}

/*
static void stringLiteral(Compiler *compiler, bool canAssign) {
    ObjString *string = noxCopyString(compiler->vm, compiler->parser->previous.chars + 1, compiler->parser->previous.length - 2);
    emitConstant(compiler, OBJ_VAL(string));
}
*/

static void literal(Compiler *compiler, bool canAssign) {
    switch (compiler->parser->previous.type) {
        case TOKEN_IDENTIFIER: {
            variableLiteral(compiler, canAssign);
            break;
        }
        case TOKEN_NUMBER: {
            numberLiteral(compiler, canAssign);
            break;
        }
        case TOKEN_TRUE: {
            emitOp(compiler, OP_TRUE);
            break;
        }
        case TOKEN_FALSE: {
            emitOp(compiler, OP_FALSE);
            break;
        }
        case TOKEN_STRING: {
            stringLiteral(compiler, canAssign);
            break;
        }
        case TOKEN_NIL: {
            emitOp(compiler, OP_NIL);
            break;
        }
        default: {
            return;  // Unreachable.
        }
    }
}

static void call(Compiler *compiler, bool canAssign) {
    int argCount = 0;
    if (!check(compiler->parser, TOKEN_RIGHT_PAREN)) {
        do {
            expression(compiler);
            argCount++;
            if (argCount == UINT8_MAX) {
                syntaxError(compiler->parser, "Too many arguments");
            }
        } while (match(compiler->parser, TOKEN_COMMA) && !check(compiler->parser, TOKEN_RIGHT_PAREN));  // A trailing comma.
    }
    consume(compiler->parser, TOKEN_RIGHT_PAREN, "Expect right paren ')' after arguments");
    emitOp(compiler, OP_CALL);
    emitByte(compiler, argCount);
    // The callee and the arguments are replaced by the result.
    adjustSlots(compiler, -argCount);
}

// `receiver->name(arguments)` calls the function in the receiver's field
// `name` with the receiver as its first argument, ahead of the ones given:
// `receiver.name(receiver, arguments)`, with the receiver evaluated once.
static bool isKeyword(Token token);

static void method(Compiler *compiler, bool canAssign) {
    Parser *parser = compiler->parser;
    (void)canAssign;

    if (isKeyword(parser->current)) {
        advance(parser);
    } else {
        consume(parser, TOKEN_IDENTIFIER, "Expect method name after '->'");
    }
    uint16_t name = makeIdentifierConstant(compiler, &parser->previous);
    if (compiler->vm->check != NULL) {
        noxCheckArrow(compiler->vm, parser->previous.chars, parser->previous.length, placeOf(parser, &parser->previous));
    }
    // Two more constants right after the name, for the VM to remember what
    // it found here (see OP_METHOD).
    makeConstant(compiler, NIL_VAL);
    makeConstant(compiler, NIL_VAL);
    // Outside the classes a private name is looked at before it is called.
    bool guarded = parser->classDepth == 0 && parser->previous.chars[0] == '_';
    consume(parser, TOKEN_LEFT_PAREN, "Expect left paren '(' after method name");

    emitOp(compiler, guarded ? OP_METHOD_GUARDED : OP_METHOD);
    emitShort(compiler, name);

    int argCount = 1;  // The receiver.
    if (!check(parser, TOKEN_RIGHT_PAREN)) {
        do {
            expression(compiler);
            argCount++;
            if (argCount == UINT8_MAX) {
                syntaxError(parser, "Too many arguments");
            }
        } while (match(parser, TOKEN_COMMA) && !check(parser, TOKEN_RIGHT_PAREN));  // A trailing comma.
    }
    consume(parser, TOKEN_RIGHT_PAREN, "Expect right paren ')' after arguments");
    emitOp(compiler, OP_CALL);
    emitByte(compiler, argCount);
    adjustSlots(compiler, -argCount);
}

static void unary(Compiler *compiler, bool canAssign) {
    // Remember the operator.
    TokenType operatorType = compiler->parser->previous.type;
    // Remember the line the operator is at.
    int operatorLine = compiler->parser->previous.line;

    // Compile the operand.
    int operandStart = compiler->function->chunk.code.count;
    parsePrecedence(compiler, PREC_UNARY);

    // A negated number constant is a constant: -1.
    Number number;
    if (operatorType == TOKEN_MINUS && endsWithNumber(compiler, operandStart, &number) && number == number) {
        foldInto(compiler, operandStart, 1, -number, operatorLine);
        return;
    }

    // Emit the operator instruction.
    switch (operatorType) {
        case TOKEN_NOT:
        case TOKEN_BANG: {
            emitOpAtLine(compiler, OP_NOT, operatorLine);
            break;
        }
        case TOKEN_MINUS: {
            emitOpAtLine(compiler, OP_NEGATE, operatorLine);
            break;
        }
        case TOKEN_HASHTAG: {
            emitOpAtLine(compiler, OP_LENGTH, operatorLine);
            break;
        }
        case TOKEN_TILDE: {
            emitOpAtLine(compiler, OP_BIT_NOT, operatorLine);
            break;
        }
        default: {
            return;  // Unreachable.
        }
    }
}

static bool isComparison(TokenType type) {
    return type == TOKEN_LESS || type == TOKEN_LESS_EQUAL || type == TOKEN_GREATER || type == TOKEN_GREATER_EQUAL;
}

static OpCode comparisonOp(TokenType type) {
    switch (type) {
        case TOKEN_LESS:       return OP_LESS;
        case TOKEN_LESS_EQUAL: return OP_LESS_EQUAL;
        case TOKEN_GREATER:    return OP_GREATER;
        default:               return OP_GREATER_EQUAL;
    }
}

static void emitSetSlot(Compiler *compiler, int slot) {
    emitOp(compiler, OP_SET_LOCAL);
    emitByte(compiler, (uint8_t)slot);
    emitOp(compiler, OP_POP);
}

// `a < b <= c` is `a < b and b <= c` with every operand evaluated at most
// once. Called with the first two operands on the stack and another
// comparison operator ahead. The verdict so far is kept in the slot of the
// first operand, with the operand the next link compares against above it.
static void comparisonChain(Compiler *compiler, TokenType operatorType, int operatorLine) {
    Parser *parser = compiler->parser;
    int slot = compiler->slotCount - 2;
    if (slot + 1 >= UINT8_COUNT) {
        syntaxError(parser, "Too many variables are in scope");
        slot = 0;
    }

    int falseJumps[UINT8_COUNT];
    int falseCount = 0;

    // [a, b] -> [a < b, b]
    emitOp(compiler, OP_DUP2);
    emitOpAtLine(compiler, comparisonOp(operatorType), operatorLine);
    emitSetSlot(compiler, slot);

    for (;;) {
        // Stop at the first link that fails, without evaluating the rest.
        emitOp(compiler, OP_GET_LOCAL);
        emitByte(compiler, (uint8_t)slot);
        if (falseCount == UINT8_COUNT) {
            syntaxError(parser, "Too many comparisons in a chain");
            return;
        }
        falseJumps[falseCount++] = emitJump(compiler, OP_JUMP_IF_FALSE);

        advance(parser);
        operatorType = parser->previous.type;
        operatorLine = parser->previous.line;
        parsePrecedence(compiler, (Precedence)(PREC_COMPARISON + 1));

        if (!isComparison(parser->current.type)) {
            break;
        }

        // [true, b, c] -> [b < c, c]
        emitOp(compiler, OP_DUP2);
        emitOpAtLine(compiler, comparisonOp(operatorType), operatorLine);
        emitSetSlot(compiler, slot);
        emitSetSlot(compiler, slot + 1);
    }

    // [true, b, c] -> [b < c]
    emitOpAtLine(compiler, comparisonOp(operatorType), operatorLine);
    emitSetSlot(compiler, slot);
    int endJump = emitJump(compiler, OP_JUMP);

    // [false, b] -> [false]
    for (int i = 0; i < falseCount; i++) {
        patchJump(compiler, falseJumps[i]);
    }
    adjustSlots(compiler, 1);
    emitOp(compiler, OP_POP);

    patchJump(compiler, endJump);
}

// `value is Class`: whether the value is an object of the class or of a
// class that inherits from it. `value is not Class` is the opposite.
static void isOperator(Compiler *compiler, bool canAssign) {
    (void)canAssign;
    // `value is not Class`, as there is `value not in list`.
    bool negated = match(compiler->parser, TOKEN_NOT);
    parsePrecedence(compiler, (Precedence)(PREC_COMPARISON + 1));
    emitOp(compiler, OP_IS);
    if (negated) {
        emitOp(compiler, OP_NOT);
    }
}

// `value in container`: whether a list has an equal item, a map the key, a
// string the piece or a range the number. `value not in container` is the
// opposite, since `not value in container` would negate the value.
static void inOperator(Compiler *compiler, bool canAssign) {
    (void)canAssign;
    Parser *parser = compiler->parser;
    bool negated = parser->previous.type == TOKEN_NOT;
    if (negated) {
        consume(parser, TOKEN_IN, "Expect 'in' after 'not'");
    }
    parsePrecedence(compiler, (Precedence)(PREC_COMPARISON + 1));
    emitOp(compiler, OP_IN);
    if (negated) {
        emitOp(compiler, OP_NOT);
    }
}

static void binary(Compiler *compiler, bool canAssign) {
    // Remember the operator.
    TokenType operatorType = compiler->parser->previous.type;
    // Remember the line the operator is at.
    int operatorLine = compiler->parser->previous.line;

    // Compile the right operand. Power is right-associative and binds tighter
    // than unary minus on its left, but accepts one on its right: -2 ** -1.
    ParseRule *rule = getRule(operatorType);
    int rightStart = compiler->function->chunk.code.count;
    // Where the left operand starts if it is a number constant, or -1.
    Number leftNumber;
    int leftStart = endsWithNumber(compiler, rightStart - 3, &leftNumber) ? rightStart - 3 : -1;
    if (operatorType == TOKEN_STAR_STAR) {
        parsePrecedence(compiler, PREC_UNARY);
    } else {
        parsePrecedence(compiler, (Precedence)(rule->precedence + 1));
    }

    if (rule->precedence == PREC_COMPARISON && isComparison(compiler->parser->current.type)) {
        comparisonChain(compiler, operatorType, operatorLine);
        return;
    }

    if (leftStart >= 0) {
        OpCode op = operatorType == TOKEN_PLUS    ? OP_ADD
                    : operatorType == TOKEN_MINUS ? OP_SUBTRACT
                    : operatorType == TOKEN_STAR  ? OP_MULTIPLY
                    : operatorType == TOKEN_SLASH ? OP_DIVIDE
                                                  : OP_COUNT;
        if (foldBinary(compiler, op, operatorLine, leftStart, rightStart)) {
            return;
        }
    }

    // Emit the operator instruction.
    switch (operatorType) {
        case TOKEN_BANG_EQUAL: {
            emitOpAtLine(compiler, OP_NOT_EQUAL, operatorLine);
            break;
        }
        case TOKEN_EQUAL_EQUAL: {
            emitOpAtLine(compiler, OP_EQUAL, operatorLine);
            break;
        }
        case TOKEN_GREATER: {
            emitBinaryOp(compiler, OP_GREATER, operatorLine, rightStart);
            break;
        }
        case TOKEN_GREATER_EQUAL: {
            emitBinaryOp(compiler, OP_GREATER_EQUAL, operatorLine, rightStart);
            break;
        }
        case TOKEN_LESS: {
            emitBinaryOp(compiler, OP_LESS, operatorLine, rightStart);
            break;
        }
        case TOKEN_LESS_EQUAL: {
            emitBinaryOp(compiler, OP_LESS_EQUAL, operatorLine, rightStart);
            break;
        }
        case TOKEN_DOT_DOT: {
            emitOpAtLine(compiler, OP_CONCAT, operatorLine);
            break;
        }
        case TOKEN_PLUS: {
            emitBinaryOp(compiler, OP_ADD, operatorLine, rightStart);
            break;
        }
        case TOKEN_MINUS: {
            emitBinaryOp(compiler, OP_SUBTRACT, operatorLine, rightStart);
            break;
        }
        case TOKEN_STAR: {
            emitBinaryOp(compiler, OP_MULTIPLY, operatorLine, rightStart);
            break;
        }
        case TOKEN_SLASH: {
            emitOpAtLine(compiler, OP_DIVIDE, operatorLine);
            break;
        }
        case TOKEN_PERCENT: {
            emitOpAtLine(compiler, OP_MODULO, operatorLine);
            break;
        }
        case TOKEN_BACKSLASH: {
            emitOpAtLine(compiler, OP_INT_DIVIDE, operatorLine);
            break;
        }
        case TOKEN_STAR_STAR: {
            emitOpAtLine(compiler, OP_POWER, operatorLine);
            break;
        }
        case TOKEN_AMP: {
            emitOpAtLine(compiler, OP_BIT_AND, operatorLine);
            break;
        }
        case TOKEN_PIPE: {
            emitOpAtLine(compiler, OP_BIT_OR, operatorLine);
            break;
        }
        case TOKEN_CARET: {
            emitOpAtLine(compiler, OP_BIT_XOR, operatorLine);
            break;
        }
        case TOKEN_LESS_LESS: {
            emitOpAtLine(compiler, OP_SHIFT_LEFT, operatorLine);
            break;
        }
        case TOKEN_GREATER_GREATER: {
            emitOpAtLine(compiler, OP_SHIFT_RIGHT, operatorLine);
            break;
        }
        default: {
            return;  // Unreachable.
        }
    }
}

static void logicalAnd(Compiler *compiler, bool canAssign) {
    int endJump = emitJump(compiler, OP_AND);

    emitOp(compiler, OP_POP);
    parsePrecedence(compiler, PREC_AND);

    patchJump(compiler, endJump);
}

static void logicalOr(Compiler *compiler, bool canAssign) {
    int endJump = emitJump(compiler, OP_OR);

    emitOp(compiler, OP_POP);
    parsePrecedence(compiler, PREC_OR);

    patchJump(compiler, endJump);
}

/* Compiler -> Collections */

// Pushes an identifier's name as a string constant (a map key or field name).
static void identifierKey(Compiler *compiler) {
    if (compiler->vm->check != NULL) {
        noxCheckField(compiler->vm, compiler->parser->previous.chars, compiler->parser->previous.length);
    }
    uint16_t constant = makeIdentifierConstant(compiler, &compiler->parser->previous);
    emitOp(compiler, OP_CONSTANT);
    emitShort(compiler, constant);
}

// Whether a token is a reserved word: `if`, `in`, `not`, ...
static bool isKeyword(Token token) {
    return (token.type >= TOKEN_AND && token.type <= TOKEN_YIELD) || token.type == TOKEN_NOT;
}

// Whether the map key coming up is a keyword used as a name, as in
// `[in = 1, match = 2]`: a keyword right before the `=`. The words that are
// values by themselves (true, false, nil) stay the values they are.
static bool isKeywordKey(Parser *parser) {
    TokenType type = parser->current.type;
    if (!isKeyword(parser->current) || type == TOKEN_TRUE || type == TOKEN_FALSE || type == TOKEN_NIL) {
        return false;
    }

    // Look one token past the keyword, then put the lexer back.
    Lexer saved = *parser->lexer;
    Token next = noxLexToken(parser->lexer);
    *parser->lexer = saved;
    return next.type == TOKEN_EQUAL;
}

// A map entry `key = value`. A bare identifier key is a string, as in
// `[name = "x"]`; any other key is an expression, as in `[(k) = v, 1 = 2]`.
static void mapEntry(Compiler *compiler) {
    if (isKeywordKey(compiler->parser)) {
        advance(compiler->parser);
        identifierKey(compiler);
    } else if (match(compiler->parser, TOKEN_IDENTIFIER)) {
        identifierKey(compiler);
    } else {
        parsePrecedence(compiler, PREC_OR);
    }
    consume(compiler->parser, TOKEN_EQUAL, "Expect '=' after map key");
    parsePrecedence(compiler, PREC_OR);
    emitOp(compiler, OP_MAP_INSERT);
}

// `[]`, `[a, b]` (lists) and `[=]`, `[k = v]` (maps). The first entry decides
// which; entries are parsed without assignment, so `[a = 1]` is a map.
static void collection(Compiler *compiler, bool canAssign) {
    Parser *parser = compiler->parser;

    if (match(parser, TOKEN_EQUAL)) {
        consume(parser, TOKEN_RIGHT_BRACKET, "Expect ']' after '=' of an empty map");
        emitOp(compiler, OP_NEW_MAP);
        return;
    }

    // Patched to OP_NEW_MAP once the first entry turns out to be a map entry.
    int kindOffset = compiler->function->chunk.code.count;
    emitOp(compiler, OP_NEW_LIST);

    if (match(parser, TOKEN_RIGHT_BRACKET)) {
        return;
    }

    bool isMap = false;
    if (isKeywordKey(parser)) {
        advance(parser);
        identifierKey(compiler);
        isMap = true;
    } else if (match(parser, TOKEN_IDENTIFIER)) {
        if (check(parser, TOKEN_EQUAL)) {
            identifierKey(compiler);
            isMap = true;
        } else {
            // The identifier starts an ordinary expression.
            literal(compiler, false);
            parseInfix(compiler, PREC_OR, false);
        }
    } else {
        parsePrecedence(compiler, PREC_OR);
        isMap = check(parser, TOKEN_EQUAL);
    }

    if (isMap) {
        compiler->function->chunk.code.values[kindOffset] = OP_NEW_MAP;
        consume(parser, TOKEN_EQUAL, "Expect '=' after map key");
        parsePrecedence(compiler, PREC_OR);
        emitOp(compiler, OP_MAP_INSERT);
    } else {
        emitOp(compiler, OP_LIST_APPEND);
    }

    while (match(parser, TOKEN_COMMA)) {
        if (check(parser, TOKEN_RIGHT_BRACKET)) {
            break;  // A trailing comma.
        }

        if (isMap) {
            mapEntry(compiler);
        } else {
            parsePrecedence(compiler, PREC_OR);
            emitOp(compiler, OP_LIST_APPEND);
        }
    }

    consume(parser, TOKEN_RIGHT_BRACKET, isMap ? "Expect ']' after map entries" : "Expect ']' after list items");
}

// With the container and key on the stack, compiles a read, an assignment or
// a compound assignment of `container[key]`. [mayBePrivate] says the key
// could be the name of a private member: code outside the classes then gets
// the instructions that refuse those.
static void indexAccess(Compiler *compiler, bool canAssign, bool mayBePrivate) {
    bool guarded = mayBePrivate && compiler->parser->classDepth == 0;
    OpCode get = guarded ? OP_GET_GUARDED : OP_GET_INDEX;
    OpCode set = guarded ? OP_SET_GUARDED : OP_SET_INDEX;
    int compoundOp;
    if (canAssign && isStoreTarget(compiler)) {
        emitStoredValue(compiler);
        emitOp(compiler, set);
    } else if (canAssign && match(compiler->parser, TOKEN_EQUAL)) {
        expression(compiler);
        emitOp(compiler, set);
    } else if (canAssign && (compoundOp = matchCompoundAssign(compiler->parser)) >= 0) {
        int operatorLine = compiler->parser->previous.line;
        emitOp(compiler, OP_DUP2);
        emitOp(compiler, get);
        int rightStart = compiler->function->chunk.code.count;
        expression(compiler);
        emitBinaryOp(compiler, (OpCode)compoundOp, operatorLine, rightStart);
        emitOp(compiler, OP_SET_INDEX);  // The read has looked at the key.
    } else {
        emitOp(compiler, get);
    }
}

// `container[key]`, or the slice `container[start:end]` where either bound
// can be left out.
static void subscript(Compiler *compiler, bool canAssign) {
    Parser *parser = compiler->parser;
    bool isSlice = check(parser, TOKEN_COLON);
    if (isSlice) {
        emitOp(compiler, OP_NIL);
    } else {
        expression(compiler);
    }

    if (match(parser, TOKEN_COLON)) {
        if (check(parser, TOKEN_RIGHT_BRACKET)) {
            emitOp(compiler, OP_NIL);
        } else {
            expression(compiler);
        }
        consume(parser, TOKEN_RIGHT_BRACKET, "Expect ']' after slice");
        emitOp(compiler, OP_SLICE);
        if (canAssign && (isStoreTarget(compiler) || check(parser, TOKEN_EQUAL) || isCompoundAssign(parser))) {
            syntaxErrorAtCurrent(parser, "Cannot assign to a slice");
        }
        return;
    }

    consume(parser, TOKEN_RIGHT_BRACKET, "Expect ']' after index");
    indexAccess(compiler, canAssign, true);
}

// `map.name` is `map["name"]`.
static void dot(Compiler *compiler, bool canAssign) {
    // Any word is a field name here, keywords too: `event.in`, `node.else`.
    if (isKeyword(compiler->parser->current)) {
        advance(compiler->parser);
    } else {
        consume(compiler->parser, TOKEN_IDENTIFIER, "Expect field name after '.'");
    }
    Parser *parser = compiler->parser;
    if (compiler->vm->check != NULL && canAssign && (isStoreTarget(compiler) || check(parser, TOKEN_EQUAL))) {
        noxCheckField(compiler->vm, parser->previous.chars, parser->previous.length);
    }
    bool isPrivate = parser->previous.chars[0] == '_';
    if (isPrivate && parser->classDepth == 0) {
        // The general instructions, which can refuse a private name.
        identifierKey(compiler);
        indexAccess(compiler, canAssign, isPrivate);
        return;
    }

    // The name as an operand, and two constants after it for the VM to
    // remember where it found the field (see OP_GET_FIELD).
    uint16_t name = makeIdentifierConstant(compiler, &parser->previous);
    makeConstant(compiler, NIL_VAL);
    makeConstant(compiler, NIL_VAL);
    int compoundOp;
    if (canAssign && isStoreTarget(compiler)) {
        emitStoredValue(compiler);
        emitOp(compiler, OP_SET_FIELD);
    } else if (canAssign && match(parser, TOKEN_EQUAL)) {
        expression(compiler);
        emitOp(compiler, OP_SET_FIELD);
    } else if (canAssign && (compoundOp = matchCompoundAssign(parser)) >= 0) {
        // x.name += value: read the field of a copy of x, then store.
        int operatorLine = parser->previous.line;
        emitOp(compiler, OP_DUP);
        emitOp(compiler, OP_GET_FIELD);
        emitShort(compiler, name);
        int rightStart = compiler->function->chunk.code.count;
        expression(compiler);
        emitBinaryOp(compiler, (OpCode)compoundOp, operatorLine, rightStart);
        emitOp(compiler, OP_SET_FIELD);
    } else {
        emitOp(compiler, OP_GET_FIELD);
    }
    emitShort(compiler, name);
}

static bool isClassOperator(TokenType type);
static void funLiteral(Compiler *compiler, bool canAssign);
static void addHiddenLocal(Compiler *compiler);

// `yield value` suspends the running fiber, handing [value] (nil if left
// out) to whoever resumed it; it evaluates to the value of the next resume.
static void yield(Compiler *compiler, bool canAssign) {
    (void)canAssign;
    if (compiler->enclosing == NULL) {
        syntaxError(compiler->parser, "Cannot yield from top-level code");
    }

    // Without a value where nothing that follows can start one: the end of
    // a statement, a bracket or an interpolation, or the block of an `if`.
    Token next = compiler->parser->current;
    switch (next.type) {
        case TOKEN_SEMICOLON:
        case TOKEN_RIGHT_PAREN:
        case TOKEN_RIGHT_BRACKET:
        case TOKEN_LEFT_BRACE:
        case TOKEN_RIGHT_BRACE:
        case TOKEN_COMMA:
        case TOKEN_COLON:
        case TOKEN_EOF: {
            emitOp(compiler, OP_NIL);
            break;
        }
        default: {
            if ((next.type == TOKEN_STRING || next.type == TOKEN_INTERPOLATION) && next.chars[0] == ')') {
                emitOp(compiler, OP_NIL);
            } else {
                parsePrecedence(compiler, PREC_OR);
            }
        }
    }
    emitOp(compiler, OP_YIELD);
}

// The most names one declaration or assignment can list.
#define MAX_TARGETS 16

/* Compiler -> Conditional expressions */

// The one expression between the braces of a branch.
static void branchValue(Compiler *compiler) {
    Parser *parser = compiler->parser;
    if (check(parser, TOKEN_RIGHT_BRACE)) {
        syntaxErrorAtCurrent(parser, "Expect expression: a branch of a conditional expression needs a value");
        return;
    }
    expression(compiler);
    if (check(parser, TOKEN_SEMICOLON)) {
        syntaxErrorAtCurrent(parser, "A branch of a conditional expression is a single expression without ';'");
        return;
    }
    consume(parser, TOKEN_RIGHT_BRACE, "Expect right brace '}' after the value of a branch");
}

// `if condition { value } else { value }` where an expression is expected.
static void ifExpr(Compiler *compiler, bool canAssign) {
    (void)canAssign;
    Parser *parser = compiler->parser;
    if (!enterNesting(parser, 1)) {
        return;
    }

    expression(compiler);
    consume(parser, TOKEN_LEFT_BRACE, "Expect left brace '{' after condition");

    int thenJump = emitJump(compiler, OP_JUMP_IF_FALSE);
    branchValue(compiler);
    int elseJump = emitJump(compiler, OP_JUMP);

    patchJump(compiler, thenJump);
    // Only one of the two branches leaves its value.
    adjustSlots(compiler, -1);

    consume(parser, TOKEN_ELSE, "Expect 'else': an if expression needs a value on both paths");
    if (match(parser, TOKEN_IF)) {
        ifExpr(compiler, false);
    } else {
        consume(parser, TOKEN_LEFT_BRACE, "Expect left brace '{' after 'else'");
        branchValue(compiler);
    }

    patchJump(compiler, elseJump);
    leaveNesting(parser, 1);
}

static void blockStmt(Compiler *compiler);

// Stores the value on top of the stack in the local [slot], and pops it.
static void storeValue(Compiler *compiler, int slot) {
    emitOp(compiler, OP_SET_LOCAL);
    emitByte(compiler, (uint8_t)slot);
    emitOp(compiler, OP_POP);
}

// The cases of a match, statement or expression, up to the brace that
// closes them: `value, value { body }` again and again. With a subject, in
// the local [subject], a value is tested for being equal to it; without
// one, for being truthy. Each test leaves its result on the stack both
// where the case body starts and where the next case starts:
//
//         <test value 1>
//         OP_OR   body      (all but the last value of a case)
//         OP_POP
//         <test value 2>
//         OP_AND  next      (the last value)
//   body: OP_POP
//         <body>
//         OP_JUMP end
//   next: OP_POP
//         ...
//
// The body is a block, or with [asValue] a single value, which takes the
// place of the subject if there is one and stays on the stack if not.
// The jumps to the end go to [endJumps]; gives how many there are.
static int matchCases(Compiler *compiler, bool hasSubject, int subject, bool asValue, int *endJumps) {
    Parser *parser = compiler->parser;
    int endCount = 0;
    int caseCount = 0;

    while (!check(parser, TOKEN_RIGHT_BRACE) && !check(parser, TOKEN_EOF)) {
        caseCount++;

        int bodyJumps[UINT8_COUNT];
        int bodyCount = 0;
        int nextJump = -1;

        for (;;) {
            if (hasSubject) {
                emitOp(compiler, OP_GET_LOCAL);
                emitByte(compiler, (uint8_t)subject);
            }
            expression(compiler);
            if (hasSubject) {
                emitOp(compiler, OP_EQUAL);
            }

            if (!match(parser, TOKEN_COMMA)) {
                nextJump = emitJump(compiler, OP_AND);
                break;
            }

            if (bodyCount == UINT8_COUNT) {
                syntaxError(parser, "Too many values in case");
                nextJump = emitJump(compiler, OP_AND);
                break;
            }
            bodyJumps[bodyCount++] = emitJump(compiler, OP_OR);
            emitOp(compiler, OP_POP);
        }

        consume(parser, TOKEN_LEFT_BRACE, "Expect left brace '{' after case value");

        for (int i = 0; i < bodyCount; i++) {
            patchJump(compiler, bodyJumps[i]);
        }
        int tested = compiler->slotCount;  // With the result of the test on the stack.
        emitOp(compiler, OP_POP);

        if (!asValue) {
            blockStmt(compiler);
        } else {
            branchValue(compiler);
            if (hasSubject) {
                storeValue(compiler, subject);
            }
        }

        if (endCount == UINT8_COUNT) {
            syntaxError(parser, "Too many cases in match");
        } else {
            endJumps[endCount++] = emitJump(compiler, OP_JUMP);
        }

        patchJump(compiler, nextJump);
        // On this path the test result is still on the stack.
        adjustSlots(compiler, tested - compiler->slotCount);
        emitOp(compiler, OP_POP);

        if (parser->panic) {
            break;
        }
    }

    if (caseCount == 0) {
        syntaxErrorAtCurrent(parser, "Expect at least one case in match");
    }
    consume(parser, TOKEN_RIGHT_BRACE, "Expect right brace '}' after match cases");
    return endCount;
}

// `match subject { a, b { value } ... } else { value }` where an expression
// is expected. The subject stays on the stack while the cases are tested, and
// the chosen value is stored in its slot.
static void matchExpr(Compiler *compiler, bool canAssign) {
    (void)canAssign;
    Parser *parser = compiler->parser;
    if (!enterNesting(parser, 1)) {
        return;
    }

    bool hasSubject = !check(parser, TOKEN_LEFT_BRACE);
    int subject = compiler->slotCount;
    if (hasSubject) {
        if (subject >= UINT8_COUNT) {
            syntaxError(parser, "Too many variables are in scope");
            subject = 0;
        }
        expression(compiler);
    }

    consume(parser, TOKEN_LEFT_BRACE, "Expect left brace '{' after match subject");

    int endJumps[UINT8_COUNT];
    int endCount = matchCases(compiler, hasSubject, subject, true, endJumps);

    consume(parser, TOKEN_ELSE, "Expect 'else': a match expression needs a value when no case matches");
    if (match(parser, TOKEN_MATCH)) {
        matchExpr(compiler, false);
    } else {
        consume(parser, TOKEN_LEFT_BRACE, "Expect left brace '{' after 'else'");
        branchValue(compiler);
    }
    if (hasSubject) {
        storeValue(compiler, subject);
    }

    for (int i = 0; i < endCount; i++) {
        patchJump(compiler, endJumps[i]);
    }
    leaveNesting(parser, 1);
}

// The three parts a loop over an iterable is made of, as a statement and
// as an expression (see forInStmt for the code they add up to).

// `iterable {` after the `in`: the iterable and the place the loop has
// come to in it, in two hidden locals. Gives the slot of the first.
static int iterable(Compiler *compiler) {
    expression(compiler);
    addHiddenLocal(compiler);
    int slot = compiler->localCount - 1;
    emitConstant(compiler, NUMBER_VAL(0));
    addHiddenLocal(compiler);
    consume(compiler->parser, TOKEN_LEFT_BRACE, "Expect left brace '{' after iterable");
    return slot;
}

// OP_FOR_ITER: pushes the next [nameCount] loop variables of the iterable
// in [slot], or jumps. Gives the place of its jump, to patch.
static int emitForIter(Compiler *compiler, int slot, int nameCount) {
    emitOp(compiler, OP_FOR_ITER);
    emitByte(compiler, (uint8_t)slot);
    emitByte(compiler, (uint8_t)nameCount);
    int jump = compiler->function->chunk.code.count;
    emitShort(compiler, 0xffff);
    return jump;
}

// Opens the scope of the body, with the loop variables OP_FOR_ITER pushed
// as its first locals.
static void loopVariables(Compiler *compiler, Token *names, int nameCount) {
    openScope(compiler);
    adjustSlots(compiler, nameCount);  // Pushed by OP_FOR_ITER.
    if (nameCount == 2 && identifiersEqual(&names[0], &names[1])) {
        syntaxError(compiler->parser, "A name is declared twice in this loop");
    }
    for (int i = 0; i < nameCount; i++) {
        addLocal(compiler, names[i]);
        markInitialized(compiler);
    }
}

// What the body of a for expression needs to know about its loop.
typedef struct {
    int listSlot;    // The slot of the list being built.
    int scopeDepth;  // Locals deeper than this are popped by break.
    int breakJumps[UINT8_COUNT];
    int breakCount;
} Collect;

static void discardLocals(Compiler *compiler, int depth);

// Compiles the body of a for expression, appending its value to the list. A
// body that is an `if` may leave out the `else`: an iteration that takes no
// branch adds nothing, which filters the elements. A branch may also be just
// `break`, which ends the loop with the list as it is.
static void collectValue(Compiler *compiler, Collect *collect) {
    Parser *parser = compiler->parser;
    if (!enterNesting(parser, 1)) {
        return;
    }

    if (match(parser, TOKEN_IF)) {
        expression(compiler);
        consume(parser, TOKEN_LEFT_BRACE, "Expect left brace '{' after condition");
        int thenJump = emitJump(compiler, OP_JUMP_IF_FALSE);
        collectValue(compiler, collect);
        consume(parser, TOKEN_RIGHT_BRACE, "Expect right brace '}' after the value of a branch");

        if (match(parser, TOKEN_ELSE)) {
            int elseJump = emitJump(compiler, OP_JUMP);
            patchJump(compiler, thenJump);
            if (check(parser, TOKEN_IF)) {
                collectValue(compiler, collect);
            } else {
                consume(parser, TOKEN_LEFT_BRACE, "Expect left brace '{' after 'else'");
                collectValue(compiler, collect);
                consume(parser, TOKEN_RIGHT_BRACE, "Expect right brace '}' after the value of a branch");
            }
            patchJump(compiler, elseJump);
        } else {
            patchJump(compiler, thenJump);
        }
    } else if (match(parser, TOKEN_BREAK)) {
        if (check(parser, TOKEN_SEMICOLON)) {
            syntaxErrorAtCurrent(parser, "In a for expression 'break' stands alone in its branch, without ';'");
        }
        discardLocals(compiler, collect->scopeDepth);
        if (collect->breakCount == UINT8_COUNT) {
            syntaxError(parser, "Too many breaks in loop");
        } else {
            collect->breakJumps[collect->breakCount++] = emitJump(compiler, OP_JUMP);
        }
    } else if (check(parser, TOKEN_RIGHT_BRACE)) {
        syntaxErrorAtCurrent(parser, "Expect expression: the body of a for expression needs a value");
    } else {
        emitOp(compiler, OP_GET_LOCAL);
        emitByte(compiler, (uint8_t)collect->listSlot);
        expression(compiler);
        if (check(parser, TOKEN_SEMICOLON)) {
            syntaxErrorAtCurrent(parser, "The body of a for expression is a single expression without ';'");
        }
        emitOp(compiler, OP_LIST_APPEND);
        emitOp(compiler, OP_POP);
    }

    leaveNesting(parser, 1);
}

// `for ... { value }` where an expression is expected: a new list of the
// body's value in each iteration. Like the statement it loops over an
// iterable (`for name in iterable`), while a condition holds (`for
// condition`) or until a break (`for`).
//
// The loop needs real local variables, and a local's index is its stack slot.
// In the middle of an expression there may be temporaries on the stack, and
// declared variables whose initializer this is: the temporaries are covered
// by hidden locals for the duration and the pending variables set aside.
//
//         OP_NEW_LIST              (hidden local: the result)
//
//   over an iterable:                    with a condition:
//         <iterable>, <0>  (hidden)      start: <condition>
//         OP_FOR_ITER exit                      OP_JUMP_IF_FALSE exit
//   body: <collect the value>                   <collect the value>
//         <pop loop variables>                  OP_LOOP start
//         OP_FOR_ITER exit                exit:
//         OP_LOOP body
//   exit: <pop iterable and position>
//
// Collecting the value is OP_GET_LOCAL list, <value>, OP_LIST_APPEND, OP_POP.
// A break pops the loop variables and jumps to exit.
static void forExpr(Compiler *compiler, bool canAssign) {
    (void)canAssign;
    Parser *parser = compiler->parser;

    // As in the statement: `for name in` and `for name, name in` iterate,
    // anything else is a condition.
    Token names[2];
    int nameCount = 0;
    bool startsWithIdentifier = false;
    if (match(parser, TOKEN_IDENTIFIER)) {
        names[nameCount++] = parser->previous;
        if (match(parser, TOKEN_COMMA)) {
            consume(parser, TOKEN_IDENTIFIER, "Expect identifier after ','");
            names[nameCount++] = parser->previous;
            consume(parser, TOKEN_IN, "Expect 'in' after loop variables");
        } else if (!match(parser, TOKEN_IN)) {
            nameCount = 0;
            startsWithIdentifier = true;
        }
    }
    if (parser->panic) {
        return;
    }

    Local pending[MAX_TARGETS];
    int pendingCount = 0;
    while (pendingCount < MAX_TARGETS && compiler->localCount > 0 &&
           compiler->locals[compiler->localCount - 1].depth == -1) {
        pending[pendingCount++] = compiler->locals[--compiler->localCount];
    }

    int padCount = compiler->slotCount - compiler->localCount;
    if (padCount < 0 || compiler->slotCount + 3 + nameCount > UINT8_COUNT) {
        syntaxError(parser, "Too many variables are in scope");
        padCount = 0;
    }

    openScope(compiler);
    for (int i = 0; i < padCount; i++) {
        addHiddenLocal(compiler);
    }

    emitOp(compiler, OP_NEW_LIST);
    addHiddenLocal(compiler);

    Collect collect;
    collect.listSlot = compiler->localCount - 1;
    collect.breakCount = 0;

    openScope(compiler);
    collect.scopeDepth = compiler->scopeDepth;

    if (nameCount > 0) {
        int iterableSlot = iterable(compiler);
        int emptyJump = emitForIter(compiler, iterableSlot, nameCount);

        int bodyStart = compiler->function->chunk.code.count;
        loopVariables(compiler, names, nameCount);
        collectValue(compiler, &collect);
        consume(parser, TOKEN_RIGHT_BRACE, "Expect right brace '}' after the body of a for expression");
        closeScope(compiler);

        int exitJump = emitForIter(compiler, iterableSlot, nameCount);
        emitLoop(compiler, bodyStart);

        patchJump(compiler, exitJump);
        patchJump(compiler, emptyJump);
    } else {
        int loopStart = compiler->function->chunk.code.count;
        int exitJump = -1;
        if (startsWithIdentifier) {
            // Finish the condition the identifier started.
            literal(compiler, true);
            parseInfix(compiler, PREC_ASSIGNMENT, true);
            consume(parser, TOKEN_LEFT_BRACE, "Expect left brace '{' after condition");
            exitJump = emitJump(compiler, OP_JUMP_IF_FALSE);
        } else if (!match(parser, TOKEN_LEFT_BRACE)) {
            expression(compiler);
            consume(parser, TOKEN_LEFT_BRACE, "Expect left brace '{' after condition");
            exitJump = emitJump(compiler, OP_JUMP_IF_FALSE);
        }

        collectValue(compiler, &collect);
        consume(parser, TOKEN_RIGHT_BRACE, "Expect right brace '}' after the body of a for expression");
        emitLoop(compiler, loopStart);

        if (exitJump >= 0) {
            patchJump(compiler, exitJump);
        } else if (collect.breakCount == 0 && !parser->panic) {
            syntaxError(parser, "A for expression without a condition needs a 'break' to end");
        }
    }

    for (int i = 0; i < collect.breakCount; i++) {
        patchJump(compiler, collect.breakJumps[i]);
    }
    closeScope(compiler);

    // The list stays on the stack as the value; the temporaries below it
    // were never this scope's to pop.
    compiler->scopeDepth--;
    compiler->localCount -= padCount + 1;
    while (pendingCount > 0) {
        compiler->locals[compiler->localCount++] = pending[--pendingCount];
    }
}

static ParseRule rules[] = {
    {group, call, PREC_CALL},            // TOKEN_LEFT_PAREN
    {NULL, NULL, PREC_NONE},             // TOKEN_RIGHT_PAREN
    {NULL, NULL, PREC_NONE},             // TOKEN_LEFT_BRACE
    {NULL, NULL, PREC_NONE},             // TOKEN_RIGHT_BRACE
    {collection, subscript, PREC_CALL},  // TOKEN_LEFT_BRACKET
    {NULL, NULL, PREC_NONE},             // TOKEN_RIGHT_BRACKET
    {NULL, NULL, PREC_NONE},             // TOKEN_COMMA
    {NULL, dot, PREC_CALL},              // TOKEN_DOT
    {NULL, binary, PREC_TERM},           // TOKEN_DOT_DOT
    {unary, NULL, PREC_NONE},            // TOKEN_HASHTAG
    {unary, binary, PREC_TERM},          // TOKEN_MINUS
    {NULL, binary, PREC_TERM},           // TOKEN_PLUS
    {NULL, NULL, PREC_NONE},             // TOKEN_SEMICOLON
    {NULL, NULL, PREC_NONE},             // TOKEN_COLON
    {NULL, method, PREC_CALL},           // TOKEN_ARROW
    {unary, NULL, PREC_NONE},            // TOKEN_TILDE
    {NULL, binary, PREC_FACTOR},         // TOKEN_SLASH
    {NULL, binary, PREC_FACTOR},         // TOKEN_STAR
    {unary, NULL, PREC_NONE},            // TOKEN_BANG
    {unary, inOperator, PREC_COMPARISON}, // TOKEN_NOT
    {NULL, binary, PREC_EQUALITY},       // TOKEN_BANG_EQUAL
    {NULL, NULL, PREC_NONE},             // TOKEN_EQUAL
    {NULL, binary, PREC_EQUALITY},       // TOKEN_EQUAL_EQUAL
    {NULL, binary, PREC_COMPARISON},     // TOKEN_GREATER
    {NULL, binary, PREC_COMPARISON},     // TOKEN_GREATER_EQUAL
    {NULL, binary, PREC_COMPARISON},     // TOKEN_LESS
    {NULL, binary, PREC_COMPARISON},     // TOKEN_LESS_EQUAL
    {NULL, binary, PREC_BIT_AND},        // TOKEN_AMP
    {NULL, logicalAnd, PREC_AND},        // TOKEN_AMP_AMP
    {NULL, binary, PREC_BIT_OR},         // TOKEN_PIPE
    {NULL, logicalOr, PREC_OR},          // TOKEN_PIPE_PIPE
    {NULL, binary, PREC_FACTOR},         // TOKEN_PERCENT
    {NULL, binary, PREC_POWER},          // TOKEN_STAR_STAR
    {NULL, NULL, PREC_NONE},             // TOKEN_PLUS_EQUAL
    {NULL, NULL, PREC_NONE},             // TOKEN_MINUS_EQUAL
    {NULL, NULL, PREC_NONE},             // TOKEN_STAR_EQUAL
    {NULL, NULL, PREC_NONE},             // TOKEN_SLASH_EQUAL
    {NULL, NULL, PREC_NONE},             // TOKEN_PERCENT_EQUAL
    {NULL, NULL, PREC_NONE},             // TOKEN_STAR_STAR_EQUAL
    {NULL, NULL, PREC_NONE},             // TOKEN_DOT_DOT_EQUAL
    {NULL, binary, PREC_BIT_XOR},        // TOKEN_CARET
    {NULL, binary, PREC_SHIFT},          // TOKEN_LESS_LESS
    {NULL, binary, PREC_SHIFT},          // TOKEN_GREATER_GREATER
    {NULL, NULL, PREC_NONE},             // TOKEN_AMP_EQUAL
    {NULL, NULL, PREC_NONE},             // TOKEN_PIPE_EQUAL
    {NULL, NULL, PREC_NONE},             // TOKEN_CARET_EQUAL
    {NULL, NULL, PREC_NONE},             // TOKEN_LESS_LESS_EQUAL
    {NULL, NULL, PREC_NONE},             // TOKEN_GREATER_GREATER_EQUAL
    {NULL, binary, PREC_FACTOR},         // TOKEN_BACKSLASH
    {NULL, NULL, PREC_NONE},             // TOKEN_BACKSLASH_EQUAL
    {literal, NULL, PREC_NONE},          // TOKEN_IDENTIFIER
    {literal, NULL, PREC_NONE},          // TOKEN_STRING
    {interpolation, NULL, PREC_NONE},    // TOKEN_INTERPOLATION
    {literal, NULL, PREC_NONE},          // TOKEN_NUMBER
    {NULL, logicalAnd, PREC_AND},        // TOKEN_AND
    {NULL, NULL, PREC_NONE},             // TOKEN_ELSE
    {literal, NULL, PREC_NONE},          // TOKEN_FALSE
    {forExpr, NULL, PREC_NONE},          // TOKEN_FOR
    {funLiteral, NULL, PREC_NONE},       // TOKEN_FUN
    {ifExpr, NULL, PREC_NONE},           // TOKEN_IF
    {literal, NULL, PREC_NONE},          // TOKEN_NIL
    {NULL, logicalOr, PREC_OR},          // TOKEN_OR
    {NULL, NULL, PREC_NONE},             // TOKEN_RETURN
    {literal, NULL, PREC_NONE},          // TOKEN_TRUE
    {NULL, NULL, PREC_NONE},             // TOKEN_VAR
    {NULL, NULL, PREC_NONE},             // TOKEN_DEF
    {NULL, NULL, PREC_NONE},             // TOKEN_BREAK
    {NULL, NULL, PREC_NONE},             // TOKEN_CONTINUE
    {matchExpr, NULL, PREC_NONE},        // TOKEN_MATCH
    {NULL, inOperator, PREC_COMPARISON}, // TOKEN_IN
    {NULL, NULL, PREC_NONE},             // TOKEN_TRY
    {NULL, NULL, PREC_NONE},             // TOKEN_DEFER
    {NULL, NULL, PREC_NONE},             // TOKEN_IMPORT
    {NULL, NULL, PREC_NONE},             // TOKEN_CLASS
    {NULL, isOperator, PREC_COMPARISON}, // TOKEN_IS
    {yield, NULL, PREC_NONE},            // TOKEN_YIELD
    {NULL, NULL, PREC_NONE},             // TOKEN_ERROR
    {NULL, NULL, PREC_NONE},             // TOKEN_EOF
};

static ParseRule *getRule(TokenType type) {
    return &rules[type];
}

/* Compiler -> Statements */

// The token after the current one, without consuming anything.
static Token peekToken(Parser *parser) {
    Lexer lexer = *parser->lexer;
    return noxLexToken(&lexer);
}

static bool skipToBlock(Lexer *lexer, Token *token);

// How a token of a string changes the nesting of the code around it:
// `"a %(` opens an interpolation, `) b"` closes one and `) b %(` does both.
static int interpolationNesting(Token token) {
    if (token.type == TOKEN_INTERPOLATION && token.chars[0] != ')') {
        return 1;
    }
    if (token.type == TOKEN_STRING && token.chars[0] == ')') {
        return -1;
    }
    return 0;
}

// How many arguments (or parameters) the brackets opened by [open] hold,
// with [lexer] just past it; -1 if [open] is no `(` or they do not close.
// How many of the parameters have a default value (`name = value`) goes
// to [defaults], if it is given.
static int argumentsAhead(Token open, Lexer lexer, int *defaults) {
    if (defaults != NULL) {
        *defaults = 0;
    }
    if (open.type != TOKEN_LEFT_PAREN) {
        return -1;
    }
    int depth = 0, count = 0;
    bool item = false;
    for (;;) {
        Token token = noxLexToken(&lexer);
        depth += interpolationNesting(token);
        if (token.type == TOKEN_EOF || token.type == TOKEN_ERROR) {
            return -1;
        }
        if (token.type == TOKEN_LEFT_PAREN || token.type == TOKEN_LEFT_BRACKET || token.type == TOKEN_LEFT_BRACE) {
            depth++;
        } else if (token.type == TOKEN_RIGHT_PAREN || token.type == TOKEN_RIGHT_BRACKET || token.type == TOKEN_RIGHT_BRACE) {
            if (--depth < 0) {
                return count + (item ? 1 : 0);
            }
        } else if (token.type == TOKEN_COMMA && depth == 0) {
            count++;
            item = false;
            continue;
        } else if (token.type == TOKEN_EQUAL && depth == 0 && defaults != NULL) {
            (*defaults)++;
        }
        item = true;
    }
}

// Whether [token], after a token of type [before], starts an expression
// with blocks of its own; [lexer] is just past it. After `.` or `->`, and
// before the `=` of a map entry, a keyword is a name.
static bool startsBlockExpression(Token token, TokenType before, Lexer lexer) {
    if (token.type != TOKEN_IF && token.type != TOKEN_MATCH && token.type != TOKEN_FOR && token.type != TOKEN_FUN) {
        return false;
    }
    return before != TOKEN_DOT && before != TOKEN_ARROW && noxLexToken(&lexer).type != TOKEN_EQUAL;
}

// Skips a block from its left brace [token] to the token after its right
// brace. False if the source ends first.
static bool skipBlock(Lexer *lexer, Token *token) {
    int depth = 0;
    for (;;) {
        switch (token->type) {
            case TOKEN_LEFT_BRACE:
                depth++;
                break;
            case TOKEN_RIGHT_BRACE:
                if (--depth == 0) {
                    *token = noxLexToken(lexer);
                    return true;
                }
                break;
            case TOKEN_EOF:
            case TOKEN_ERROR:
                return false;
            default:
                break;
        }
        *token = noxLexToken(lexer);
    }
}

// Skips an expression that has blocks of its own, from its first word
// [token] to the token after it: `if c { a } else { b }`, `match s { ... }
// else { ... }`, `for ... { ... }` or `fun (...) { ... }`. Their braces
// must not be taken for the block of the statement around them.
static bool skipBlockExpression(Lexer *lexer, Token *token) {
    TokenType type = token->type;
    *token = noxLexToken(lexer);
    if (!skipToBlock(lexer, token) || !skipBlock(lexer, token)) {
        return false;
    }
    if (type == TOKEN_FOR || type == TOKEN_FUN) {
        return true;
    }
    // `else` and another `if` or `match`, or the last block.
    if (token->type != TOKEN_ELSE) {
        return true;
    }
    *token = noxLexToken(lexer);
    if (token->type == TOKEN_IF || token->type == TOKEN_MATCH) {
        return skipBlockExpression(lexer, token);
    }
    return skipBlock(lexer, token);
}

// Skips the tokens up to the left brace that opens a block, outside any
// parentheses or brackets and any expression with blocks of its own: the
// end of a condition or a match subject. False if the source ends first.
static bool skipToBlock(Lexer *lexer, Token *token) {
    int depth = 0;
    TokenType before = TOKEN_EOF;
    for (;;) {
        if (startsBlockExpression(*token, before, *lexer)) {
            if (!skipBlockExpression(lexer, token)) {
                return false;
            }
            before = TOKEN_RIGHT_BRACE;
            continue;
        }
        before = token->type;
        depth += interpolationNesting(*token);
        switch (token->type) {
            case TOKEN_LEFT_PAREN:
            case TOKEN_LEFT_BRACKET:
                depth++;
                break;
            case TOKEN_RIGHT_PAREN:
            case TOKEN_RIGHT_BRACKET:
                depth--;
                break;
            case TOKEN_LEFT_BRACE:
                if (depth <= 0) {
                    return true;
                }
                break;
            case TOKEN_EOF:
            case TOKEN_ERROR:
            case TOKEN_SEMICOLON:
                return false;
            default:
                break;
        }
        *token = noxLexToken(lexer);
    }
}

// Looks ahead, without consuming anything, at the `if` or `match` that is
// [token]: whether its first branch holds a value (`{ x * 2 }`) and not
// statements. Only then can it be a value at all, so a function whose whole
// body it is returns it: `fun (x) { if x < 0 { -x } else { x } }`.
static bool branchesHoldValues(Lexer lexer, Token token) {
    bool isMatch = token.type == TOKEN_MATCH;
    token = noxLexToken(&lexer);
    if (!skipToBlock(&lexer, &token)) {
        return false;
    }
    if (isMatch) {
        // Past the brace of the match, up to the block of its first case.
        token = noxLexToken(&lexer);
        if (token.type == TOKEN_RIGHT_BRACE || !skipToBlock(&lexer, &token)) {
            return false;
        }
    }

    // [token] is the left brace of the first branch.
    token = noxLexToken(&lexer);
    switch (token.type) {
        case TOKEN_RIGHT_BRACE:
        case TOKEN_LEFT_BRACE:
        case TOKEN_VAR:
        case TOKEN_DEF:
        case TOKEN_FOR:
        case TOKEN_TRY:
        case TOKEN_DEFER:
        case TOKEN_CLASS:
        case TOKEN_RETURN:
        case TOKEN_BREAK:
        case TOKEN_CONTINUE:
        case TOKEN_IMPORT:
            return false;
        case TOKEN_IF:
        case TOKEN_MATCH:
            return branchesHoldValues(lexer, token);
        case TOKEN_FUN: {
            // `fun name(` declares; `fun (` starts a value, or a statement
            // that does something with one: the semicolon tells.
            Lexer after = lexer;
            if (noxLexToken(&after).type == TOKEN_IDENTIFIER) {
                return false;
            }
            break;
        }
        default:
            break;
    }

    // A statement ends with a semicolon; a value has none of its own.
    int depth = 0;
    for (;;) {
        switch (token.type) {
            case TOKEN_LEFT_PAREN:
            case TOKEN_LEFT_BRACKET:
            case TOKEN_LEFT_BRACE:
                depth++;
                break;
            case TOKEN_RIGHT_PAREN:
            case TOKEN_RIGHT_BRACKET:
                depth--;
                break;
            case TOKEN_RIGHT_BRACE:
                if (depth == 0) {
                    return true;
                }
                depth--;
                break;
            case TOKEN_SEMICOLON:
                if (depth == 0) {
                    return false;
                }
                break;
            case TOKEN_EOF:
            case TOKEN_ERROR:
                return false;
            default:
                break;
        }
        token = noxLexToken(&lexer);
    }
}

// [bodyStart]: this is the first thing in the body of a function. If the
// body ends right after the expression, with no semicolon, the function
// returns its value: `fun (x) { x * 2 }`.
static void exprStmt(Compiler *compiler, bool bodyStart) {
    expression(compiler);
    if (bodyStart && check(compiler->parser, TOKEN_RIGHT_BRACE)) {
        if (compiler->isInit) {
            // Nothing is out of step: the body ends here as it should.
            syntaxErrorAtCurrent(compiler->parser, "Cannot return a value from 'init'");
            compiler->parser->panic = false;
        }
        emitReturnOp(compiler);
        return;
    }
    consume(compiler->parser, TOKEN_SEMICOLON, "Expect semicolon ';' after expression");
    emitDiscard(compiler);
}

// The statements up to [end] (a right brace, or the end of the script).
// For a check: what follows a statement that always leaves is never run,
// and is told as one span from its first statement to its last, which an
// editor can take away whole.
static void statements(Compiler *compiler, TokenType end) {
    Parser *parser = compiler->parser;
    Token leaving = parser->current;  // The statement that left first; its type EOF: none.
    Token unreachable = parser->current;
    leaving.type = TOKEN_EOF;
    while (!check(parser, end) && !check(parser, TOKEN_EOF)) {
        Token first = parser->current;
        statement(compiler);
        if (leaving.type == TOKEN_EOF && compiler->vm->check != NULL &&
            (first.type == TOKEN_RETURN || first.type == TOKEN_BREAK || first.type == TOKEN_CONTINUE) &&
            !check(parser, end) && !check(parser, TOKEN_EOF)) {
            leaving = first;
            unreachable = parser->current;
        }
    }
    if (leaving.type != TOKEN_EOF && !parser->hadError) {
        CheckPlace place = placeOf(parser, &unreachable);
        CheckPlace last = placeOf(parser, &parser->previous);
        if (place.offset >= 0 && last.offset >= place.offset) {
            place.length = last.offset + last.length - place.offset;
        }
        noxCheckWarn(compiler->vm, place, "Unreachable code after '%.*s'.", leaving.length, leaving.chars);
    }
}

static void block(Compiler *compiler) { statements(compiler, TOKEN_RIGHT_BRACE); }

static void blockStmt(Compiler *compiler) {
    openScope(compiler);
    block(compiler);
    consume(compiler->parser, TOKEN_RIGHT_BRACE, "Unterminated block");
    closeScope(compiler);
}

// Looks ahead, without consuming anything, for a comma among the values of
// a `return`: one outside any brackets, before the semicolon.
static bool returnsSeveral(Parser *parser) {
    Lexer lexer = *parser->lexer;
    Token token = parser->current;
    int depth = 0;
    TokenType before = TOKEN_RETURN;
    for (;;) {
        // The commas of an expression with blocks are its own: `return
        // for k, v in m { v };` returns one value.
        if (startsBlockExpression(token, before, lexer)) {
            if (!skipBlockExpression(&lexer, &token)) {
                return false;
            }
            before = TOKEN_RIGHT_BRACE;
            continue;
        }
        before = token.type;
        depth += interpolationNesting(token);
        switch (token.type) {
            case TOKEN_LEFT_PAREN:
            case TOKEN_LEFT_BRACKET:
            case TOKEN_LEFT_BRACE:
                depth++;
                break;
            case TOKEN_RIGHT_PAREN:
            case TOKEN_RIGHT_BRACKET:
            case TOKEN_RIGHT_BRACE:
                if (--depth < 0) {
                    return false;
                }
                break;
            case TOKEN_ERROR:
            case TOKEN_EOF:
                return false;
            case TOKEN_SEMICOLON:
                // Inside brackets a semicolon belongs to a function body.
                if (depth == 0) {
                    return false;
                }
                break;
            case TOKEN_COMMA:
                if (depth == 0) {
                    return true;
                }
                break;
            default:
                break;
        }
        token = noxLexToken(&lexer);
    }
}

// For a check: tells it what the module being compiled returns here, if
// that is plain to see: nothing, or a map written out with names for keys,
// `return [area = area, sides = 4];`. Looks ahead and consumes nothing.
static void checkReturn(Compiler *compiler) {
    VM *vm = compiler->vm;
    Lexer lexer = *compiler->parser->lexer;
    Token token = compiler->parser->current;
    // A return inside a block is one of several ways the module may end.
    if (compiler->scopeDepth != 1 || token.type != TOKEN_LEFT_BRACKET) {
        noxCheckReturn(vm, token.type == TOKEN_SEMICOLON && compiler->scopeDepth == 1, placeOf(compiler->parser, &compiler->parser->previous));
        return;
    }

    token = noxLexToken(&lexer);
    bool known = true;
    if (token.type == TOKEN_EQUAL) {
        token = noxLexToken(&lexer);  // [=], the empty map.
    } else {
        while (known) {
            Token key = token;
            known = (key.type == TOKEN_IDENTIFIER || isKeyword(key)) && noxLexToken(&lexer).type == TOKEN_EQUAL;
            if (!known) {
                break;
            }
            // The value, when it is a name alone: `area = area`.
            Lexer ahead = lexer;
            Token value = noxLexToken(&ahead);
            TokenType next = noxLexToken(&ahead).type;
            bool named = value.type == TOKEN_IDENTIFIER && (next == TOKEN_COMMA || next == TOKEN_RIGHT_BRACKET);
            noxCheckExport(vm, key.chars, key.length, placeOf(compiler->parser, &key), named ? value.chars : NULL, value.length);

            // Past the value, to the comma or the bracket that ends it.
            int depth = 0;
            for (;;) {
                token = noxLexToken(&lexer);
                depth += interpolationNesting(token);
                if (token.type == TOKEN_LEFT_PAREN || token.type == TOKEN_LEFT_BRACKET || token.type == TOKEN_LEFT_BRACE) {
                    depth++;
                } else if (token.type == TOKEN_RIGHT_PAREN || token.type == TOKEN_RIGHT_BRACKET || token.type == TOKEN_RIGHT_BRACE) {
                    if (--depth < 0) {
                        break;
                    }
                } else if (token.type == TOKEN_EOF || token.type == TOKEN_ERROR || (token.type == TOKEN_COMMA && depth == 0)) {
                    break;
                }
            }
            if (token.type != TOKEN_COMMA) {
                break;
            }
            token = noxLexToken(&lexer);
            if (token.type == TOKEN_RIGHT_BRACKET) {
                break;  // A trailing comma.
            }
        }
    }

    // Anything after the map makes the value something else: `[...].x`.
    known = known && token.type == TOKEN_RIGHT_BRACKET && noxLexToken(&lexer).type == TOKEN_SEMICOLON;
    noxCheckReturn(vm, known, placeOf(compiler->parser, &compiler->parser->previous));
}

static void returnStmt(Compiler *compiler) {
    if (compiler->isDefer) {
        syntaxError(compiler->parser, "Cannot return from a defer block");
    }
    if (compiler->vm->check != NULL && compiler->enclosing == NULL && noxCheckIsModule(compiler->vm)) {
        checkReturn(compiler);
    }
    if (match(compiler->parser, TOKEN_SEMICOLON)) {
        emitReturn(compiler);
    } else {
        if (compiler->isInit) {
            syntaxErrorAtCurrent(compiler->parser, "Cannot return a value from 'init'");
        }
        if (returnsSeveral(compiler->parser)) {
            // return a, b;  A list of the values, for `var x, y = f();`.
            emitOp(compiler, OP_NEW_LIST);
            do {
                expression(compiler);
                emitOp(compiler, OP_LIST_APPEND);
            } while (match(compiler->parser, TOKEN_COMMA));
        } else {
            expression(compiler);
        }
        consume(compiler->parser, TOKEN_SEMICOLON, "Expect semicolon ';' after expression");
        leaveHandlersToReturn(compiler);
        emitReturnOp(compiler);
    }
}

static void ifStmt(Compiler *compiler) {
    expression(compiler);
    consume(compiler->parser, TOKEN_LEFT_BRACE, "Expect left brace '{' after condition");

    int thenJump = emitJump(compiler, OP_JUMP_IF_FALSE);

    blockStmt(compiler);

    // Without an else there is nothing for the then branch to jump over.
    if (!match(compiler->parser, TOKEN_ELSE)) {
        patchJump(compiler, thenJump);
        return;
    }

    int elseJump = emitJump(compiler, OP_JUMP);

    patchJump(compiler, thenJump);

    if (match(compiler->parser, TOKEN_IF)) {
        ifStmt(compiler);
    } else {
        consume(compiler->parser, TOKEN_LEFT_BRACE, "Expect left brace '{' after 'else'");
        blockStmt(compiler);
    }

    patchJump(compiler, elseJump);
}

// Emit the pops for the locals that a jump out to [depth] leaves behind. The
// compiler keeps tracking them, since the code after the jump is still in
// their scope.
static void discardLocals(Compiler *compiler, int depth) {
    int slotCount = compiler->slotCount;

    for (int i = compiler->localCount - 1; i >= 0 && compiler->locals[i].depth > depth; i--) {
        emitOp(compiler, compiler->locals[i].isUpvalue ? OP_CLOSE_UPVALUE : OP_POP);
    }

    compiler->slotCount = slotCount;
}

static void breakStmt(Compiler *compiler) {
    if (compiler->loop == NULL) {
        syntaxError(compiler->parser, "Cannot use 'break' outside of a loop");
        return;
    }
    consume(compiler->parser, TOKEN_SEMICOLON, "Expect semicolon ';' after 'break'");

    Loop *loop = compiler->loop;
    // The deferred blocks first: they are kept in locals.
    leaveHandlers(compiler, loop->tryDepth);
    discardLocals(compiler, loop->scopeDepth);

    if (loop->breakCount == UINT8_COUNT) {
        syntaxError(compiler->parser, "Too many breaks in loop");
        return;
    }
    loop->breakJumps[loop->breakCount++] = emitJump(compiler, OP_JUMP);
}

static void continueStmt(Compiler *compiler) {
    if (compiler->loop == NULL) {
        syntaxError(compiler->parser, "Cannot use 'continue' outside of a loop");
        return;
    }
    consume(compiler->parser, TOKEN_SEMICOLON, "Expect semicolon ';' after 'continue'");

    Loop *loop = compiler->loop;
    // The deferred blocks first: they are kept in locals.
    leaveHandlers(compiler, loop->tryDepth);
    discardLocals(compiler, loop->scopeDepth);

    // Where the loop goes next is only known at the end of its body.
    if (loop->continueCount == UINT8_COUNT) {
        syntaxError(compiler->parser, "Too many continues in loop");
        return;
    }
    loop->continueJumps[loop->continueCount++] = emitJump(compiler, OP_JUMP);
}

// Append a copy of the code in [start, end) of the current chunk. Used to
// repeat a loop condition; jumps inside it are relative, so they still work.
static void copyCode(Compiler *compiler, int start, int end) {
    Chunk *chunk = &compiler->function->chunk;
    for (int i = start; i < end; i++) {
        // Read through the chunk each time: writing may reallocate it.
        noxWriteChunk(compiler->vm, chunk, chunk->code.values[i], noxChunkLine(chunk, i));
    }
}

// for condition { body } else { ... }
//
// The else branch runs when the body never ran: the condition was false the
// first time. Only then is the condition tested in two places, so plain loops
// keep their simple shape:
//
//   loop: <condition>                    <condition>
//         OP_JUMP_IF_FALSE exit          OP_JUMP_IF_FALSE else
//         <body>                   body: <body>
//         OP_LOOP loop                   <condition again>
//   exit:                                OP_JUMP_IF_FALSE exit
//                                        OP_LOOP body
//                                  exit: OP_JUMP end
//                                  else: <else branch>
//                                   end:
static void addLocal(Compiler *compiler, Token identifier);
static void forInStmt(Compiler *compiler, Token first);

static void forStmt(Compiler *compiler) {
    Parser *parser = compiler->parser;
    int forLine = parser->previous.line;
    int loopStart = compiler->function->chunk.code.count;

    // `for name in` and `for name, name in` iterate; anything else is a
    // condition. Telling them apart takes one token after the identifier.
    bool startsWithIdentifier = false;
    if (match(parser, TOKEN_IDENTIFIER)) {
        if (check(parser, TOKEN_IN) || check(parser, TOKEN_COMMA)) {
            forInStmt(compiler, parser->previous);
            return;
        }
        startsWithIdentifier = true;
    }

    Loop loop;
    loop.enclosing = compiler->loop;
    loop.scopeDepth = compiler->scopeDepth;
    loop.breakCount = 0;
    loop.continueCount = 0;
    loop.tryDepth = compiler->tryDepth;
    compiler->loop = &loop;

    if (startsWithIdentifier) {
        // Finish the condition the identifier started.
        literal(compiler, true);
        parseInfix(compiler, PREC_ASSIGNMENT, true);
        consume(parser, TOKEN_LEFT_BRACE, "Expect left brace '{' after condition");
    } else if (match(parser, TOKEN_LEFT_BRACE)) {
        emitOp(compiler, OP_TRUE);
    } else {
        expression(compiler);
        consume(parser, TOKEN_LEFT_BRACE, "Expect left brace '{' after condition");
    }
    int conditionEnd = compiler->function->chunk.code.count;

    int firstExitJump = emitJump(compiler, OP_JUMP_IF_FALSE);

    int bodyStart = compiler->function->chunk.code.count;
    blockStmt(compiler);

    // The token after the body tells whether there is an else branch.
    bool hasElse = check(parser, TOKEN_ELSE);

    for (int i = 0; i < loop.continueCount; i++) {
        patchJump(compiler, loop.continueJumps[i]);
    }
    emitLine(compiler, forLine);

    int exitJump = firstExitJump;
    if (hasElse) {
        copyCode(compiler, loopStart, conditionEnd);
        adjustSlots(compiler, 1);  // The condition's value.
        exitJump = emitJump(compiler, OP_JUMP_IF_FALSE);
        emitLoop(compiler, bodyStart);
    } else {
        emitLoop(compiler, loopStart);
    }

    patchJump(compiler, exitJump);

    if (hasElse) {
        advance(parser);  // The 'else'.
        int endJump = emitJump(compiler, OP_JUMP);

        patchJump(compiler, firstExitJump);

        compiler->loop = loop.enclosing;  // break/continue in else belong outside.
        if (match(parser, TOKEN_FOR)) {
            forStmt(compiler);
        } else {
            consume(parser, TOKEN_LEFT_BRACE, "Expect left brace '{' after 'else'");
            blockStmt(compiler);
        }

        patchJump(compiler, endJump);
    }

    // A break skips the pop above (the condition is not on the stack inside
    // the body) and the else branch (the body ran).
    for (int i = 0; i < loop.breakCount; i++) {
        patchJump(compiler, loop.breakJumps[i]);
    }

    compiler->loop = loop.enclosing;
}

// Declares a hidden local (an empty name cannot clash) for the value on top
// of the stack.
static void addHiddenLocal(Compiler *compiler) {
    Token hidden = compiler->parser->previous;
    hidden.chars = "";
    hidden.length = 0;
    addLocal(compiler, hidden);
    compiler->locals[compiler->localCount - 1].depth = compiler->scopeDepth;
}

// for value in iterable { body } else { ... }
// for key, value in iterable { body } else { ... }
//
// Lists and strings give index and element, maps give key and value in
// insertion order; with one name, lists and strings give the element and maps
// the key. The loop variables are fresh in each iteration, so closures capture
// each one separately. As with other loops, the else branch runs when the
// body never ran.
//
//         <iterable>               (hidden local)
//         <0>                      (hidden local: the iteration position)
//         OP_FOR_ITER else         (pushes the loop variables, or jumps)
//   body: <body>
//         <pop loop variables>     (continue lands here)
//         OP_FOR_ITER exit
//         OP_LOOP body
//   exit: <pop hidden locals>      (break lands here)
//         OP_JUMP end
//   else: <pop hidden locals>
//         <else branch>
//    end:
static void forInStmt(Compiler *compiler, Token first) {
    Parser *parser = compiler->parser;

    Token names[2];
    int nameCount = 1;
    names[0] = first;
    if (match(parser, TOKEN_COMMA)) {
        consume(parser, TOKEN_IDENTIFIER, "Expect identifier after ','");
        names[nameCount++] = parser->previous;
    }
    consume(parser, TOKEN_IN, "Expect 'in' after loop variables");

    openScope(compiler);
    int iterableSlot = iterable(compiler);

    Loop loop;
    loop.enclosing = compiler->loop;
    loop.scopeDepth = compiler->scopeDepth;
    loop.breakCount = 0;
    loop.continueCount = 0;
    loop.tryDepth = compiler->tryDepth;
    compiler->loop = &loop;

    int elseJump = emitForIter(compiler, iterableSlot, nameCount);

    int bodyStart = compiler->function->chunk.code.count;
    loopVariables(compiler, names, nameCount);
    blockStmt(compiler);
    closeScope(compiler);

    // continue already popped the loop variables.
    for (int i = 0; i < loop.continueCount; i++) {
        patchJump(compiler, loop.continueJumps[i]);
    }
    emitLine(compiler, first.line);

    int exitJump = emitForIter(compiler, iterableSlot, nameCount);
    emitLoop(compiler, bodyStart);

    // Breaks land here too, with only the hidden locals left; so does an
    // empty iterable when there is no else branch.
    bool hasElse = check(parser, TOKEN_ELSE);
    patchJump(compiler, exitJump);
    if (!hasElse) {
        patchJump(compiler, elseJump);
    }
    for (int i = 0; i < loop.breakCount; i++) {
        patchJump(compiler, loop.breakJumps[i]);
    }
    compiler->loop = loop.enclosing;
    closeScope(compiler);

    if (hasElse) {
        advance(parser);  // The 'else'.
        int endJump = emitJump(compiler, OP_JUMP);

        patchJump(compiler, elseJump);
        adjustSlots(compiler, 2);
        emitOp(compiler, OP_POP);
        emitOp(compiler, OP_POP);

        if (match(parser, TOKEN_FOR)) {
            forStmt(compiler);
        } else {
            consume(parser, TOKEN_LEFT_BRACE, "Expect left brace '{' after 'else'");
            blockStmt(compiler);
        }

        patchJump(compiler, endJump);
    }
}

// match subject { value, value { ... } value { ... } } else { ... }
//
// Runs the first case with a value equal to the subject; there is no
// fallthrough. Without a subject, the first case whose value is truthy runs.
// The cases are compiled by matchCases, as those of a match expression.
static void matchStmt(Compiler *compiler) {
    Parser *parser = compiler->parser;

    // The subject lives in a hidden local; its empty name cannot clash.
    bool hasSubject = !check(parser, TOKEN_LEFT_BRACE);
    openScope(compiler);
    int subject = 0;
    if (hasSubject) {
        expression(compiler);
        Token hidden = parser->previous;
        hidden.chars = "";
        hidden.length = 0;
        addLocal(compiler, hidden);
        compiler->locals[compiler->localCount - 1].depth = compiler->scopeDepth;
        subject = compiler->localCount - 1;
    }

    consume(parser, TOKEN_LEFT_BRACE, "Expect left brace '{' after match subject");

    int endJumps[UINT8_COUNT];
    int endCount = matchCases(compiler, hasSubject, subject, false, endJumps);

    if (match(parser, TOKEN_ELSE)) {
        if (match(parser, TOKEN_MATCH)) {
            matchStmt(compiler);
        } else {
            consume(parser, TOKEN_LEFT_BRACE, "Expect left brace '{' after 'else'");
            blockStmt(compiler);
        }
    }

    for (int i = 0; i < endCount; i++) {
        patchJump(compiler, endJumps[i]);
    }

    closeScope(compiler);  // Pops the subject.
}

static uint16_t declareVariable(Compiler *compiler, Token *identifier) {
    // Global variables are implicitly declared.
    if (compiler->scopeDepth == 0) {
        uint16_t slot = globalSlot(compiler, identifier);
        VM *vm = compiler->vm;
        // A constant cannot be declared again, by this script or once it has
        // its value. (One whose script never ran can.)
        if (slot < vm->globalConstants.count && vm->globalConstants.values[slot] != 0 &&
            (vm->globalConstants.values[slot] == vm->compilations || !IS_UNDEFINED(vm->globalValues.values[slot]))) {
            if (vm->globalConstants.values[slot] < 0) {
                syntaxError(compiler->parser, "'%.*s' is built in and cannot be declared again", identifier->length, identifier->chars);
            } else {
                syntaxError(compiler->parser, "Constant '%.*s' is already defined", identifier->length, identifier->chars);
            }
        } else if (vm->globalDeclared.values[slot] == vm->compilations) {
            // Twice in one script is a mistake; a later script (or a line
            // typed into the REPL) may declare the name again.
            syntaxError(compiler->parser, "'%.*s' is already declared in this script", identifier->length, identifier->chars);
        }
        vm->globalDeclared.values[slot] = vm->compilations;
        if (vm->check != NULL) {
            noxCheckGlobalDeclaration(vm, slot);
            noxCheckGlobalDeclared(vm, slot, placeOf(compiler->parser, identifier));
        }
        return slot;
    }

    for (int i = compiler->localCount - 1; i >= 0; i--) {
        Local *local = &compiler->locals[i];
        if (local->depth != -1 && local->depth < compiler->scopeDepth) {
            break;
        }

        if (identifiersEqual(identifier, &local->identifier)) {
            syntaxError(compiler->parser, "'%.*s' is already declared in this scope", identifier->length, identifier->chars);
        }
    }

    addLocal(compiler, *identifier);

    return 0;
}

static void initializeVariable(Compiler *compiler) {
    if (compiler->scopeDepth == 0) {
        return;
    }

    markInitialized(compiler);
}

static void defineVariable(Compiler *compiler, uint16_t global) {
    if (compiler->scopeDepth > 0) {
        initializeVariable(compiler);
        return;
    }

    emitOp(compiler, OP_DEFINE_GLOBAL);
    emitShort(compiler, global);
}

// import name;
// import folder.name;
// import folder.name as other;
//
// Runs the module (found by the host's loader under its whole dotted name)
// once and binds what it returned to a variable named after the last part
// of the path, or after `as` if that is given. `as` is a word only here.
// Makes the variable just declared as [name] (in the global [slot] at the
// top level) one that cannot be assigned to.
static void fixVariable(Compiler *compiler, uint16_t slot, Token *name) {
    Parser *parser = compiler->parser;
    VM *vm = compiler->vm;
    if (compiler->scopeDepth > 0) {
        compiler->locals[compiler->localCount - 1].isConstant = true;
    } else if (!parser->panic) {
        if (vm->globalAssigned.values[slot]) {
            syntaxError(parser, "Cannot make '%.*s' a constant: it is assigned to elsewhere", name->length, name->chars);
        }
        vm->globalConstants.values[slot] = vm->compilations;
    }
}

static void importStmt(Compiler *compiler) {
    Parser *parser = compiler->parser;
    char path[NOX_MAX_MODULE_NAME + 1];
    int length = 0;
    Token name;
    Token first = parser->current;  // The path, for a check: from here to its last part.
    Token last = first;

    do {
        consume(parser, TOKEN_IDENTIFIER, length == 0 ? "Expect module name after 'import'" : "Expect module name after '.'");
        name = parser->previous;
        if (name.type != TOKEN_IDENTIFIER) {
            break;
        }
        if (length + name.length + 1 > NOX_MAX_MODULE_NAME) {
            syntaxError(parser, "The name of a module can be at most %d characters", NOX_MAX_MODULE_NAME);
            break;
        }
        if (length > 0) {
            path[length++] = '.';
        }
        memcpy(path + length, name.chars, (size_t)name.length);
        length += name.length;
        last = name;
    } while (match(parser, TOKEN_DOT));

    bool renamed = check(parser, TOKEN_IDENTIFIER) && parser->current.length == 2 && memcmp(parser->current.chars, "as", 2) == 0;
    if (renamed) {
        advance(parser);
        consume(parser, TOKEN_IDENTIFIER, "Expect variable name after 'as'");
        name = parser->previous;
    }

    uint16_t module = makeConstant(compiler, OBJ_VAL(noxCopyString(compiler->vm, path, length)));
    // Another script may import into the same global again.
    if (compiler->scopeDepth == 0) {
        uint16_t slot = globalSlot(compiler, &name);
        VM *vm = compiler->vm;
        if (vm->globalImported.values[slot] && vm->globalConstants.values[slot] != vm->compilations) {
            vm->globalConstants.values[slot] = 0;
        }
    }
    uint16_t global = declareVariable(compiler, &name);
    fixVariable(compiler, global, &name);  // The module, for as long as the name is there.
    if (compiler->scopeDepth == 0) {
        compiler->vm->globalImported.values[global] = 1;
    }
    if (compiler->vm->check != NULL && !parser->hadError) {
        Token whole = first;
        whole.length = (int)(last.chars + last.length - first.chars);
        int unit = noxCheckImport(compiler->vm, path, length, placeOf(parser, &whole), compiler->enclosing == NULL,
                                  compiler->scopeDepth == 0 ? global : -1);
        *importOf(compiler, &name, compiler->scopeDepth == 0 ? global : -1) = unit;
        // Without `as` the variable has the module's name: renaming it
        // would rename what is imported.
        noxCheckBinds(compiler->vm, placeOf(parser, &name), unit, !renamed);
        if (renamed) {
            noxCheckModuleName(compiler->vm, placeOf(parser, &whole), unit);
        }
        reportIfUnused(compiler);
    }

    emitOp(compiler, OP_IMPORT);
    emitShort(compiler, module);
    consume(parser, TOKEN_SEMICOLON, "Expect semicolon ';' after module name");

    defineVariable(compiler, global);
}


// Compiles the right-hand side of a declaration or assignment with [count]
// names on its left: either one value for each, or a single list that is
// unpacked into them at run time.
static void assignedValues(Compiler *compiler, int count) {
    Parser *parser = compiler->parser;
    int values = 0;

    do {
        expression(compiler);
        values++;
    } while (match(parser, TOKEN_COMMA));

    if (values == 1 && count > 1) {
        emitOp(compiler, OP_UNPACK);
        emitByte(compiler, (uint8_t)count);
        adjustSlots(compiler, count - 1);
    } else if (values != count) {
        syntaxError(parser, "Expect %d values or one list to unpack but got %d values", count, values);
    }
}

// var name;  var name = value;  def name = value;
// var a, b = 1, 2;  var a, b = list;
//
// `def` declares constants: they need a value and cannot be assigned to,
// which the compiler checks.
static void declarationStmt(Compiler *compiler, bool isConstant) {
    Parser *parser = compiler->parser;
    Token names[MAX_TARGETS];
    uint16_t globals[MAX_TARGETS];
    int count = 0;

    do {
        consume(parser, TOKEN_IDENTIFIER, "Expect identifier");
        if (count == MAX_TARGETS) {
            syntaxError(parser, "Too many names in one declaration");
            count = 0;
        }
        names[count] = parser->previous;
        globals[count] = declareVariable(compiler, &names[count]);
        reportIfUnused(compiler);

        if (isConstant) {
            fixVariable(compiler, globals[count], &names[count]);
        }
        count++;
    } while (match(parser, TOKEN_COMMA));

    if (match(parser, TOKEN_EQUAL)) {
        assignedValues(compiler, count);
    } else if (isConstant) {
        syntaxErrorAtCurrent(parser, "Expect '=' after the name: a constant needs a value");
    } else {
        for (int i = 0; i < count; i++) {
            emitOp(compiler, OP_NIL);
        }
    }
    consume(parser, TOKEN_SEMICOLON, "Expect semicolon ';' after expression");

    if (compiler->scopeDepth > 0) {
        // The values sit in the slots of the new locals, in order.
        for (int i = 0; i < count; i++) {
            markLocalInitialized(compiler, compiler->localCount - count + i);
        }
    } else {
        for (int i = count - 1; i >= 0; i--) {
            emitOp(compiler, OP_DEFINE_GLOBAL);
            emitShort(compiler, globals[i]);
        }
    }
}

// What it takes to continue parsing from a remembered place in the source.
typedef struct sParseState {
    Lexer lexer;
    Token current;
    Token previous;
} ParseState;

static void saveParseState(Parser *parser, ParseState *state) {
    state->lexer = *parser->lexer;
    state->current = parser->current;
    state->previous = parser->previous;
}

// A parse that was given up stays at its end.
static void restoreParseState(Parser *parser, ParseState *state) {
    if (parser->aborted) {
        return;
    }
    *parser->lexer = state->lexer;
    parser->current = state->current;
    parser->previous = state->previous;
}

// Looks ahead, without consuming anything, for a statement of the form
// `target, target = ...`. Returns the number of targets (0 if it is some
// other statement) and for each one where it starts and the token that ends
// it, plus where the right-hand side starts.
static int scanMultipleAssignment(Parser *parser, ParseState starts[], const char *ends[], ParseState *values) {
    Lexer lexer = *parser->lexer;
    Token token = parser->current;
    int depth = 0;
    int count = 0;

    saveParseState(parser, &starts[0]);

    TokenType before = TOKEN_EOF;
    for (;;) {
        // The commas of an expression with blocks are its own: `a, for k,
        // v in m { v }[0] = ...` has two targets.
        if (startsBlockExpression(token, before, lexer)) {
            if (!skipBlockExpression(&lexer, &token)) {
                return 0;
            }
            before = TOKEN_RIGHT_BRACE;
            continue;
        }
        before = token.type;
        depth += interpolationNesting(token);
        switch (token.type) {
            case TOKEN_LEFT_PAREN:
            case TOKEN_LEFT_BRACKET:
            case TOKEN_LEFT_BRACE:
                depth++;
                break;
            case TOKEN_RIGHT_PAREN:
            case TOKEN_RIGHT_BRACKET:
            case TOKEN_RIGHT_BRACE:
                if (--depth < 0) {
                    return 0;
                }
                break;
            case TOKEN_SEMICOLON:
            case TOKEN_ERROR:
            case TOKEN_EOF:
                // Inside brackets a semicolon belongs to a function body.
                if (depth == 0 || token.type != TOKEN_SEMICOLON) {
                    return 0;
                }
                break;
            case TOKEN_COMMA:
            case TOKEN_EQUAL: {
                if (depth > 0) {
                    break;
                }
                if (token.type == TOKEN_EQUAL && count == 0) {
                    return 0;  // An ordinary assignment.
                }
                if (count == MAX_TARGETS) {
                    return 0;
                }
                ends[count++] = token.chars;

                ParseState *next = token.type == TOKEN_EQUAL ? values : &starts[count < MAX_TARGETS ? count : 0];
                next->previous = token;
                next->current = noxLexToken(&lexer);
                next->lexer = lexer;
                if (token.type == TOKEN_EQUAL) {
                    return count;
                }
                token = next->current;
                continue;
            }
            default:
                break;
        }
        token = noxLexToken(&lexer);
    }
}

// a, b = b, a;  list[0], map.key = 1, 2;  quotient, rest = divide(7, 2);
//
// Every value on the right is computed before anything is assigned, then the
// targets are assigned from left to right. The targets come first in the
// source, so the parser goes back to them after the values:
//
//         <value 1> ... <value n>      (or <list> OP_UNPACK n)
//         <target 1 = value 1> OP_POP  (the value is read from its slot)
//         ...
//         OP_POP x n
static void multipleAssignmentStmt(Compiler *compiler, int count, ParseState starts[], const char *ends[],
                                   ParseState *values) {
    Parser *parser = compiler->parser;
    int base = compiler->slotCount;

    restoreParseState(parser, values);
    assignedValues(compiler, count);

    ParseState end;
    saveParseState(parser, &end);

    if (base + count > UINT8_COUNT) {
        syntaxError(parser, "Too many variables are in scope");
    }

    // A target inside the target of another multiple assignment keeps
    // within that one's limit too, since it ends before it.
    const char *outerLimit = parser->limit;
    for (int i = 0; i < count && !parser->panic; i++) {
        restoreParseState(parser, &starts[i]);
        compiler->storeEnd = ends[i];
        compiler->storeSlot = base + i;
        compiler->stored = false;
        parser->limit = ends[i];

        parsePrecedence(compiler, PREC_ASSIGNMENT);

        parser->limit = outerLimit;
        compiler->storeEnd = NULL;
        if (!compiler->stored) {
            syntaxError(parser, "Invalid assignment target");
            break;
        }
        emitDiscard(compiler);
    }

    // Even after an error: going on from inside a target would compile the
    // values again, and the values of every such statement inside them.
    restoreParseState(parser, &end);
    for (int i = 0; i < count; i++) {
        emitOp(compiler, OP_POP);
    }
    consume(parser, TOKEN_SEMICOLON, "Expect semicolon ';' after expression");
}

// Compiles a parameter list and body, leaving the new closure on the stack.
// A nested function costs more C stack than a nested expression: its
// compiler state lives there.
#define FUNCTION_NESTING 4

static int functionBody(Compiler *compiler, ObjString *identifier, bool isInit);

// Compiles a function from its parameter list on. Returns how many
// parameters it has, or -1 if it is nested too deep to compile.
static int functionOfKind(Compiler *compiler, ObjString *identifier, bool isInit) {
    int arity = -1;
    if (enterNesting(compiler->parser, FUNCTION_NESTING)) {
        arity = functionBody(compiler, identifier, isInit);
    } else {
        emitOp(compiler, OP_NIL);  // Keeps the slot count right; never run.
    }
    leaveNesting(compiler->parser, FUNCTION_NESTING);
    return arity;
}

static void function(Compiler *compiler, ObjString *identifier) {
    functionOfKind(compiler, identifier, false);
}

// Ends the function [functionCompiler] was compiling and has [compiler],
// the one around it, make a closure of it.
static void emitClosure(Compiler *compiler, Compiler *functionCompiler) {
    ObjFunction *fn = closeCompiler(functionCompiler);

    uint16_t constant = makeConstant(compiler, OBJ_VAL(fn));
    emitOp(compiler, OP_CLOSURE);
    emitShort(compiler, constant);

    for (int i = 0; i < fn->upvalueCount; i++) {
        emitByte(compiler, functionCompiler->upvalues[i].isLocal ? 1 : 0);
        emitByte(compiler, functionCompiler->upvalues[i].index);
    }
}

// `= value` after the newest parameter: the value it has when the call
// leaves it out, worked out anew at each such call, with the parameters
// before it in scope. [after] parameters follow, which lie above it on
// the stack and are not to be named yet:
//
//         OP_GET_LOCAL parameter
//         OP_JUMP_IF_GIVEN given
//         <value>
//         OP_SET_LOCAL parameter
//         OP_POP
//  given:
static void defaultValue(Compiler *compiler, int after) {
    int parameter = compiler->localCount - 1;
    compiler->function->defaults++;
    if (after < 0 || compiler->localCount + after > UINT8_COUNT) {
        after = 0;  // A list that does not close, or is too long: reported elsewhere.
    }
    for (int i = 0; i < after; i++) {
        adjustSlots(compiler, 1);
        addHiddenLocal(compiler);
    }

    emitOp(compiler, OP_GET_LOCAL);
    emitByte(compiler, (uint8_t)parameter);
    int given = emitJump(compiler, OP_JUMP_IF_GIVEN);
    parsePrecedence(compiler, PREC_OR);
    emitOp(compiler, OP_SET_LOCAL);
    emitByte(compiler, (uint8_t)parameter);
    emitOp(compiler, OP_POP);
    patchJump(compiler, given);

    compiler->localCount -= after;
    adjustSlots(compiler, -after);
}

static int functionBody(Compiler *compiler, ObjString *identifier, bool isInit) {
    Compiler functionCompiler;
    initCompiler(compiler->vm, compiler->parser, &functionCompiler, identifier);
    functionCompiler.isInit = isInit;
    functionCompiler.classId = compiler->parser->methodClass;  // Not that of a function inside it.
    compiler->parser->methodClass = -1;
    int line = functionCompiler.parser->previous.line;

    openScope(&functionCompiler);

    // The parameter list. A default value is worked out over the
    // parameters after it, which are on the stack already: how many
    // there are is read ahead.
    int parameters = argumentsAhead(functionCompiler.parser->current, *functionCompiler.parser->lexer, NULL);
    consume(functionCompiler.parser, TOKEN_LEFT_PAREN, "Expect left paren '(' after identifier");
    if (!check(functionCompiler.parser, TOKEN_RIGHT_PAREN)) {
        do {
            functionCompiler.function->arity++;
            if (functionCompiler.function->arity > UINT8_MAX) {
                syntaxErrorAtCurrent(functionCompiler.parser, "Too many parameters");
            }

            consume(functionCompiler.parser, TOKEN_IDENTIFIER, "Expect identifier");
            uint16_t paramConstant = declareVariable(&functionCompiler, &functionCompiler.parser->previous);
            defineVariable(&functionCompiler, paramConstant);
            adjustSlots(&functionCompiler, 1);  // The argument is already on the stack.
            if (match(functionCompiler.parser, TOKEN_EQUAL)) {
                defaultValue(&functionCompiler, parameters - functionCompiler.function->arity);
            } else if (functionCompiler.function->defaults > 0) {
                syntaxError(functionCompiler.parser, "A parameter without a default value cannot follow one that has it");
            }
        } while (match(functionCompiler.parser, TOKEN_COMMA) && !check(functionCompiler.parser, TOKEN_RIGHT_PAREN));  // A trailing comma.
    }
    consume(functionCompiler.parser, TOKEN_RIGHT_PAREN, "Expect right paren ')' after parameters");
    emitHook(&functionCompiler, NOX_HOOK_CALL, line);  // The first instruction: the parameters are in scope.

    // The body.
    consume(functionCompiler.parser, TOKEN_LEFT_BRACE, "Expect left brace '{' after right paren ')'");
    functionCompiler.bodyStart = true;
    block(&functionCompiler);
    consume(functionCompiler.parser, TOKEN_RIGHT_BRACE, "Unterminated block");

    // The scope of the parameters and the body is not closed: returning
    // drops the variables and closes the captured ones.

    if (isInit && functionCompiler.function->arity == 0) {
        syntaxError(functionCompiler.parser, "'init' needs a parameter for the object it sets up");
    }
    int arity = functionCompiler.function->arity;
    emitClosure(compiler, &functionCompiler);
    return arity;
}

// An anonymous function expression: `fun (params) { body }`.
static void funLiteral(Compiler *compiler, bool canAssign) {
    if (isClassOperator(compiler->parser->current.type)) {
        syntaxErrorAtCurrent(compiler->parser, "An operator can only be declared in a class");
        advance(compiler->parser);
    }
    function(compiler, noxCopyString(compiler->vm, "anonymous", 9));
}

// `fun name(...) { ... }`. A `fun` without a name after it starts an
// expression statement (statementBody): `fun () { ... }();`.
static void funStmt(Compiler *compiler) {
    Parser *parser = compiler->parser;
    consume(parser, TOKEN_IDENTIFIER, "Expect identifier");
    Token name = parser->previous;
    uint16_t global = declareVariable(compiler, &name);
    reportIfUnused(compiler);
    if (compiler->vm->check != NULL) {
        int defaults;
        int arity = argumentsAhead(parser->current, *parser->lexer, &defaults);
        noxCheckFunction(compiler->vm, name.chars, name.length, placeOf(parser, &name).offset, compiler->scopeDepth == 0 ? global : -1,
                         compiler->enclosing == NULL && compiler->scopeDepth <= 1, arity, defaults);
    }
    initializeVariable(compiler);

    function(compiler, noxCopyString(compiler->vm, compiler->parser->previous.chars, compiler->parser->previous.length));

    defineVariable(compiler, global);
}

// Whether the initial value of a field coming up is a constant: a number
// (maybe negative), a plain string, true, false or nil, right before the
// `;`. Such a value is shared by every object, safely, and costs nothing
// when an object is made.
static bool isConstantField(Parser *parser) {
    Lexer saved = *parser->lexer;
    Token token = parser->current;
    if (token.type == TOKEN_MINUS) {
        token = noxLexToken(parser->lexer);
        if (token.type != TOKEN_NUMBER) {
            *parser->lexer = saved;
            return false;
        }
    }
    bool literal = token.type == TOKEN_NUMBER || token.type == TOKEN_STRING || token.type == TOKEN_TRUE ||
                   token.type == TOKEN_FALSE || token.type == TOKEN_NIL;
    bool ends = literal && noxLexToken(parser->lexer).type == TOKEN_SEMICOLON;
    *parser->lexer = saved;
    return ends;
}

// A field whose initial value has to be computed for every object, like
// `var items = [];`, becomes a function of the class: it takes the new
// object and assigns the field.
static void fieldInitializer(Compiler *compiler, Token *name) {
    VM *vm = compiler->vm;
    Compiler initializer;
    initCompiler(vm, compiler->parser, &initializer, noxCopyString(vm, name->chars, name->length));
    openScope(&initializer);

    Token self;
    self.type = TOKEN_IDENTIFIER;
    self.chars = "self";
    self.length = 4;
    self.line = name->line;
    initializer.function->arity = 1;
    defineVariable(&initializer, declareVariable(&initializer, &self));
    adjustSlots(&initializer, 1);

    emitOp(&initializer, OP_GET_LOCAL);
    emitByte(&initializer, 1);
    emitOp(&initializer, OP_CONSTANT);
    emitShort(&initializer, makeIdentifierConstant(&initializer, name));
    expression(&initializer);
    emitOp(&initializer, OP_SET_INDEX);
    emitOp(&initializer, OP_POP);
    emitOp(&initializer, OP_FIELDS_END);

    closeScope(&initializer);
    emitClosure(compiler, &initializer);
    emitOp(compiler, OP_CLASS_INITIALIZER);
}

// `var name;`, `var a, b;` or `var name = value;` in a class.
static void fieldDeclaration(Compiler *compiler) {
    Parser *parser = compiler->parser;
    int count = 0;
    Token name;
    do {
        if (isKeyword(parser->current)) {
            advance(parser);
        } else {
            consume(parser, TOKEN_IDENTIFIER, "Expect field name");
        }
        name = parser->previous;
        count++;
        if (parser->checkClass >= 0) {
            noxCheckClassMember(compiler->vm, parser->checkClass, name.chars, name.length, -1, 0);
        }

        if (count > 1 || !check(parser, TOKEN_EQUAL)) {
            emitOp(compiler, OP_NIL);
            emitOp(compiler, OP_CLASS_FIELD);
            emitShort(compiler, makeIdentifierConstant(compiler, &name));
        }
    } while (match(parser, TOKEN_COMMA));

    if (match(parser, TOKEN_EQUAL)) {
        if (count > 1) {
            syntaxError(parser, "A field with an initial value needs a 'var' of its own");
        } else if (isConstantField(parser)) {
            expression(compiler);
            emitOp(compiler, OP_CLASS_FIELD);
            emitShort(compiler, makeIdentifierConstant(compiler, &name));
        } else {
            emitOp(compiler, OP_NIL);
            emitOp(compiler, OP_CLASS_FIELD);
            emitShort(compiler, makeIdentifierConstant(compiler, &name));
            if (enterNesting(parser, FUNCTION_NESTING)) {
                fieldInitializer(compiler, &name);
            }
            leaveNesting(parser, FUNCTION_NESTING);
        }
    }
    consume(parser, TOKEN_SEMICOLON, "Expect semicolon ';' after field");
}

// class Name is Parent { var field = value; fun method(self) { } }
//
// Makes a class and binds it to a variable, like `fun` does a function. The
// class stays on top of the stack while its body adds to it.
// The operators a class can give a meaning to, by a function named after
// the sign.
static bool isClassOperator(TokenType type) {
    switch (type) {
        case TOKEN_PLUS:
        case TOKEN_MINUS:
        case TOKEN_STAR:
        case TOKEN_SLASH:
        case TOKEN_EQUAL_EQUAL:
        case TOKEN_LESS:
        case TOKEN_LESS_EQUAL:
            return true;
        default:
            return false;
    }
}

// What a class inherits from is named: a class of the same script, or
// module.Name, so that what it has can always be known before it runs.
static bool namesParent(Parser *parser) {
    if (parser->current.type != TOKEN_IDENTIFIER) {
        return false;
    }
    Lexer lexer = *parser->lexer;
    Token next = noxLexToken(&lexer);
    if (next.type == TOKEN_DOT) {
        if (noxLexToken(&lexer).type != TOKEN_IDENTIFIER) {
            return false;
        }
        next = noxLexToken(&lexer);
    }
    return next.type == TOKEN_LEFT_BRACE;
}

// For a check: what the class [id] inherits from, a class of the same
// script or module.Name (namesParent). A name before the dot that is not
// a module is told as NOX_CHECK_UNKNOWN, with that name.
static void checkParent(Compiler *compiler, int id) {
    Parser *parser = compiler->parser;
    Token first = parser->current;
    Lexer lexer = *parser->lexer;
    if (noxLexToken(&lexer).type != TOKEN_DOT) {
        noxCheckParent(compiler->vm, id, NOX_CHECK_SAME_SCRIPT, first.chars, first.length, placeOf(parser, &first));
        return;
    }
    Token member = noxLexToken(&lexer);
    int global = localNamed(compiler, &first) == NULL ? globalSlot(compiler, &first) : -1;
    int *import = importOf(compiler, &first, global);
    if (import != NULL && *import >= 0) {
        noxCheckParent(compiler->vm, id, *import, member.chars, member.length, placeOf(parser, &member));
    } else {
        noxCheckParent(compiler->vm, id, NOX_CHECK_UNKNOWN, first.chars, first.length, placeOf(parser, &first));
    }
}

static void classStmt(Compiler *compiler) {
    Parser *parser = compiler->parser;
    consume(parser, TOKEN_IDENTIFIER, "Expect class name");
    Token name = parser->previous;
    uint16_t nameConstant = makeIdentifierConstant(compiler, &name);
    uint16_t global = declareVariable(compiler, &name);
    reportIfUnused(compiler);

    emitOp(compiler, OP_CLASS);
    emitShort(compiler, nameConstant);
    int savedClass = parser->checkClass;
    parser->checkClass = compiler->vm->check != NULL ? noxCheckClass(compiler->vm, name.chars, name.length, placeOf(parser, &name)) : -1;

    // What it inherits from cannot name the class (it is not there yet:
    // the slot of a local class holds it while it is made)...
    if (match(parser, TOKEN_IS)) {
        if (!namesParent(parser)) {
            syntaxErrorAtCurrent(parser, "Expect a class name or module.Name after 'is'");
        } else if (parser->checkClass >= 0) {
            checkParent(compiler, parser->checkClass);
        }
        parsePrecedence(compiler, PREC_CALL);
        emitOp(compiler, OP_INHERIT);
    }
    // ...but a local class can be named by its own functions.
    initializeVariable(compiler);

    consume(parser, TOKEN_LEFT_BRACE, "Expect left brace '{' before class body");
    parser->classDepth++;
    while (!check(parser, TOKEN_RIGHT_BRACE) && !check(parser, TOKEN_EOF)) {
        if (match(parser, TOKEN_VAR)) {
            fieldDeclaration(compiler);
        } else if (match(parser, TOKEN_FUN)) {
            bool isOperator = isClassOperator(parser->current.type);
            if (isOperator || isKeyword(parser->current)) {
                advance(parser);
            } else {
                consume(parser, TOKEN_IDENTIFIER, "Expect function name");
            }
            Token function = parser->previous;
            bool isInit = function.length == 4 && memcmp(function.chars, "init", 4) == 0;
            if (parser->checkClass >= 0) {
                int defaults;
                int arity = argumentsAhead(parser->current, *parser->lexer, &defaults);
                noxCheckClassMember(compiler->vm, parser->checkClass, function.chars, function.length, arity, defaults);
                parser->methodClass = parser->checkClass;
            }
            int arity = functionOfKind(compiler, noxCopyString(compiler->vm, function.chars, function.length), isInit);

            // An operator takes its operands and nothing else.
            if (isOperator && function.type == TOKEN_MINUS && arity == 1) {
                function.chars = NOX_UNARY_MINUS;
                function.length = (int)strlen(NOX_UNARY_MINUS);
            } else if (isOperator && arity != 2 && arity >= 0) {
                if (function.type == TOKEN_MINUS) {
                    syntaxError(parser, "Operator '-' takes one or two parameters");
                } else {
                    syntaxError(parser, "An operator takes two parameters");
                }
            }
            emitOp(compiler, OP_CLASS_METHOD);
            emitShort(compiler, makeIdentifierConstant(compiler, &function));
        } else {
            syntaxErrorAtCurrent(parser, "Expect 'var' or 'fun' in a class");
            advance(parser);
        }
        if (parser->panic) {
            synchronize(parser);
        }
    }
    parser->classDepth--;
    parser->checkClass = savedClass;
    consume(parser, TOKEN_RIGHT_BRACE, "Unterminated class body");

    defineVariable(compiler, global);
}

// A place for one more handler. When there are too many it is the last one
// again, after an error.
static Handler *pushHandler(Compiler *compiler) {
    if (compiler->tryDepth == NOX_MAX_HANDLERS) {
        syntaxError(compiler->parser, "Too many try blocks and defers inside one another");
        compiler->tryDepth--;
    }
    return &compiler->handlers[compiler->tryDepth++];
}

// defer { block }
//
// The block runs when the block the defer is written in ends, whichever way
// that happens: by reaching its end, by a return, break or continue, or by
// an error passing through. Several run last one first. It is compiled as
// a function without parameters and kept in a hidden local; an error on
// the way is caught, the block is run and the error raised again.
//
//          OP_CLOSURE block     (a hidden local)
//          OP_TRY handler
//          <the rest of the enclosing block>
//          <see closeDefers>
static void deferStmt(Compiler *compiler) {
    Parser *parser = compiler->parser;
    if (compiler->scopeDepth == 0) {
        syntaxError(parser, "Cannot use 'defer' outside of a block");
    }

    Compiler blockCompiler;
    initCompiler(compiler->vm, parser, &blockCompiler, noxCopyString(compiler->vm, "defer", 5));
    blockCompiler.isDefer = true;
    int line = parser->previous.line;
    openScope(&blockCompiler);
    emitHook(&blockCompiler, NOX_HOOK_CALL, line);
    consume(parser, TOKEN_LEFT_BRACE, "Expect left brace '{' after 'defer'");
    block(&blockCompiler);
    consume(parser, TOKEN_RIGHT_BRACE, "Unterminated block");
    emitClosure(compiler, &blockCompiler);
    addHiddenLocal(compiler);

    int handlerJump = emitJump(compiler, OP_TRY);
    Handler *handler = pushHandler(compiler);
    handler->isDefer = true;
    handler->slot = compiler->localCount - 1;
    handler->scopeDepth = compiler->scopeDepth;
    handler->handlerJump = handlerJump;
}

// try { body } else name { handler }
//
// An error raised in the body (or in anything it calls) unwinds the stack to
// where the try began and runs the else block, with the error in `name`: the
// value given to error(), or the message of a runtime error. The name is
// optional. Like the else of for and match, it runs when the body did not
// finish.
//
//          OP_TRY handler
//          <body>
//          OP_END_TRY
//          OP_JUMP end
// handler: <else block>     (the error value is a local)
//     end:
static void tryStmt(Compiler *compiler) {
    Parser *parser = compiler->parser;

    consume(parser, TOKEN_LEFT_BRACE, "Expect left brace '{' after 'try'");
    int handlerJump = emitJump(compiler, OP_TRY);
    Handler *handler = pushHandler(compiler);
    handler->isDefer = false;
    blockStmt(compiler);
    compiler->tryDepth--;
    emitOp(compiler, OP_END_TRY);
    int endJump = emitJump(compiler, OP_JUMP);

    patchJump(compiler, handlerJump);
    consume(parser, TOKEN_ELSE, "Expect 'else' after try block");

    openScope(compiler);
    adjustSlots(compiler, 1);  // The VM pushes the error.
    if (match(parser, TOKEN_IDENTIFIER)) {
        addLocal(compiler, parser->previous);
        markInitialized(compiler);
    } else {
        addHiddenLocal(compiler);
    }
    consume(parser, TOKEN_LEFT_BRACE, "Expect left brace '{' after 'else'");
    blockStmt(compiler);
    closeScope(compiler);

    patchJump(compiler, endJump);
}

static void statementBody(Compiler *compiler);

static void statement(Compiler *compiler) {
    Parser *parser = compiler->parser;
    if (enterNesting(parser, 1)) {
        statementBody(compiler);
    }
    leaveNesting(parser, 1);
}

static void statementBody(Compiler *compiler) {
    // Under nox_set_debug every statement starts by saying so; a block
    // leaves it to the statements in it.
    if (!check(compiler->parser, TOKEN_LEFT_BRACE)) {
        emitLine(compiler, compiler->parser->current.line);
    }
    bool bodyStart = compiler->bodyStart;
    compiler->bodyStart = false;

    // A function whose body is one `if` or `match` with values in its
    // branches returns the value, as with any other single expression.
    if (bodyStart && (check(compiler->parser, TOKEN_IF) || check(compiler->parser, TOKEN_MATCH)) &&
        branchesHoldValues(*compiler->parser->lexer, compiler->parser->current)) {
        exprStmt(compiler, true);
        if (compiler->parser->panic) {
            synchronize(compiler->parser);
        }
        return;
    }

    if (check(compiler->parser, TOKEN_FUN) && peekToken(compiler->parser).type == TOKEN_IDENTIFIER) {
        advance(compiler->parser);
        funStmt(compiler);
    } else if (match(compiler->parser, TOKEN_CLASS)) {
        classStmt(compiler);
    } else if (match(compiler->parser, TOKEN_VAR)) {
        declarationStmt(compiler, false);
    } else if (match(compiler->parser, TOKEN_DEF)) {
        declarationStmt(compiler, true);
    } else if (match(compiler->parser, TOKEN_FOR)) {
        forStmt(compiler);
    } else if (match(compiler->parser, TOKEN_IF)) {
        ifStmt(compiler);
    } else if (match(compiler->parser, TOKEN_RETURN)) {
        returnStmt(compiler);
    } else if (match(compiler->parser, TOKEN_BREAK)) {
        breakStmt(compiler);
    } else if (match(compiler->parser, TOKEN_CONTINUE)) {
        continueStmt(compiler);
    } else if (match(compiler->parser, TOKEN_IMPORT)) {
        importStmt(compiler);
    } else if (match(compiler->parser, TOKEN_DEFER)) {
        deferStmt(compiler);
    } else if (match(compiler->parser, TOKEN_TRY)) {
        tryStmt(compiler);
    } else if (match(compiler->parser, TOKEN_MATCH)) {
        matchStmt(compiler);
    } else if (match(compiler->parser, TOKEN_LEFT_BRACE)) {
        blockStmt(compiler);
    } else {
        ParseState starts[MAX_TARGETS];
        ParseState values;
        const char *ends[MAX_TARGETS];
        // Any expression may start a target: `a`, `f()[0]`, `(x).y`.
        int targets = scanMultipleAssignment(compiler->parser, starts, ends, &values);

        if (targets > 0) {
            multipleAssignmentStmt(compiler, targets, starts, ends, &values);
        } else {
            exprStmt(compiler, bodyStart);
        }
    }

    if (compiler->parser->panic) {
        synchronize(compiler->parser);
    }
}

static ObjFunction *compile(VM *vm, const char *identifier, const char *source, bool isModule) {
    Lexer lexer;
    noxInitLexer(&lexer, source);

    vm->compilations++;

    Parser parser;
    parser.vm = vm;
    parser.chunk = identifier;
    parser.lexer = &lexer;
    parser.source = source;
    parser.sourceEnd = source + strlen(source);
    parser.hadError = false;
    parser.panic = false;
    parser.nesting = 0;
    parser.aborted = false;
    parser.classDepth = 0;
    parser.checkClass = -1;
    parser.methodClass = -1;
    parser.limit = NULL;

    Compiler compiler;
    initCompiler(vm, &parser, &compiler, noxCopyString(vm, identifier, (int)strlen(identifier)));
    compiler.function->inModule = isModule;
    emitHook(&compiler, NOX_HOOK_CALL, 1);

    if (isModule) {
        openScope(&compiler);
    }

    advance(vm->compiler->parser);
    statements(vm->compiler, TOKEN_EOF);
    advance(vm->compiler->parser);  // The end: the closing return is on its line.

    ObjFunction *function = closeCompiler(vm->compiler);

    return compiler.parser->hadError ? NULL : function;
}

ObjFunction *noxCompile(VM *vm, const char *identifier, const char *source) {
    return compile(vm, identifier, source, false);
}

ObjFunction *noxCompileModule(VM *vm, const char *identifier, const char *source) {
    return compile(vm, identifier, source, true);
}

void noxMarkCompilerRoots(VM *vm) {
    for (Compiler *compiler = vm->compiler; compiler != NULL; compiler = compiler->enclosing) {
        noxMarkObject(vm, (Obj *)compiler->function);
    }
}
