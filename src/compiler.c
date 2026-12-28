#include "compiler.h"

#include "ahead.h"
#include "check.h"
#include "lexer.h"
#include "memory.h"
#include "number.h"
#include "profile.h"
#include "utf8.h"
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
    // Set by a mistake until the next statement: what is said meanwhile
    // would only be about the first.
    bool panic;
    // How many braces are open after the previous token.
    int braces;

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
// A function inside another costs more C stack than an expression does: its
// compiler state lives there. The functions that hold one are NOX_NOINLINE,
// or every statement would cost as much.
#define FUNCTION_NESTING 4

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

// Jumps to one place that comes later in the code.
typedef struct {
    int at[UINT8_COUNT];
    int count;
} Jumps;

// The innermost loop being compiled, for break and continue.
typedef struct sLoop {
    struct sLoop *enclosing;
    int scopeDepth;  // Locals deeper than this are popped by break/continue.
    Jumps breaks;
    Jumps continues;
    int tryDepth;  // Try blocks that break/continue would leave are ended.
} Loop;

struct sCompiler {
    struct sCompiler *enclosing;
    Loop *loop;
    int lastOp;  // The offset of the last instruction, or -1.
    int jumpTarget;  // The latest offset some jump lands on, or -1.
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
    // What an operator between two operands does, or a word or a sign that
    // stands before one, or a compound assignment before it assigns.
    OpCode op;
} ParseRule;

// The op of a rule that has none: no operator loads a constant.
#define NO_OPERATOR OP_CONSTANT

/* Static Declarations */

static const ParseRule *getRule(TokenType type);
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
    if (parser->previous.type == TOKEN_LEFT_BRACE) {
        parser->braces++;
    } else if (parser->previous.type == TOKEN_RIGHT_BRACE && parser->braces > 0) {
        parser->braces--;
    }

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

static bool check(Parser *parser, TokenType type) {
    return parser->current.type == type;
}

// Whether a statement starts at the current token: a word that starts one, as
// all do but expressions and blocks, at the start of a line. In the middle
// of one it may as well be part of the mistake or of an expression.
static bool startsStatement(const Parser *parser) {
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
        case TOKEN_TRY:
            return parser->current.line != parser->previous.line;
        default:
            return false;
    }
}

// Goes on after a mistake, to where the next statement may start: after a
// semicolon, at its word, or else where the block ends that the statement
// with the mistake is in. [braces] were open around that.
static NOX_NOINLINE void synchronize(Parser *parser, int braces) {
    parser->panic = false;
    for (; !check(parser, TOKEN_EOF); advance(parser)) {
        if (parser->braces > braces) {
            continue;  // In a block of the statement itself.
        }
        if (parser->previous.type == TOKEN_SEMICOLON || startsStatement(parser) ||
            (check(parser, TOKEN_RIGHT_BRACE) && braces > 0)) {
            return;
        }
    }
}

// After a mistake it takes nothing: a token that comes up then belongs to
// what is around the statement, not to it.
static void consume(Parser *parser, TokenType type, const char *message) {
    if (parser->panic) {
        return;
    }
    if (check(parser, type)) {
        advance(parser);
        return;
    }

    syntaxErrorAtCurrent(parser, message);
}

// The token after the current one, without consuming anything.
static Token peekToken(Parser *parser) {
    Lexer lexer = *parser->lexer;
    return noxLexToken(&lexer);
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

static void adjustSlots(Compiler *compiler, int delta) {
    compiler->slotCount += delta;
    if (compiler->slotCount > compiler->function->maxSlots) {
        compiler->function->maxSlots = compiler->slotCount;
    }
}

static void emitOpAtLine(Compiler *compiler, OpCode op, int line) {
    compiler->lastOp = compiler->function->chunk.code.count;
    emitByteAtLine(compiler, (uint8_t)op, line);
    adjustSlots(compiler, noxOpInfo[op].effect);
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
}

static void emitShortAtLine(Compiler *compiler, uint16_t value, int line) {
    emitByteAtLine(compiler, (value >> 8) & 0xff, line);
    emitByteAtLine(compiler, value & 0xff, line);
}

static void emitShort(Compiler *compiler, uint16_t value) {
    emitShortAtLine(compiler, value, compiler->parser->previous.line);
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

static void emitConstantAtLine(Compiler *compiler, Value value, int line) {
    // Add the constant before emitting: until it is in the chunk, nothing
    // keeps a freshly created object alive, and emitting may collect.
    uint16_t constant = makeConstant(compiler, value);
    emitOpAtLine(compiler, OP_CONSTANT, line);
    emitShortAtLine(compiler, constant, line);
}

static void emitConstant(Compiler *compiler, Value value) {
    emitConstantAtLine(compiler, value, compiler->parser->previous.line);
}

static int emitJump(Compiler *compiler, OpCode op) {
    emitOp(compiler, op);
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

// Emits one more of the [jumps]; [what] they are is told when they are too
// many.
static void addJump(Compiler *compiler, Jumps *jumps, OpCode op, const char *what) {
    if (jumps->count == UINT8_COUNT) {
        syntaxError(compiler->parser, "Too many %s", what);
        return;
    }
    jumps->at[jumps->count++] = emitJump(compiler, op);
}

// Makes the jumps land here.
static void patchJumps(Compiler *compiler, const Jumps *jumps) {
    for (int i = 0; i < jumps->count; i++) {
        patchJump(compiler, jumps->at[i]);
    }
}

// The number of the constant that the instruction at [offset] names.
static int constantAt(const Chunk *chunk, int offset) {
    return (chunk->code.values[offset + 1] << 8) | chunk->code.values[offset + 2];
}

// The instruction the code so far ends with, or OP_COUNT when there is none
// or something jumps to after it: what it leaves on the stack is on top
// whichever way the code got there.
static OpCode endingOp(const Compiler *compiler) {
    const Chunk *chunk = &compiler->function->chunk;
    if (compiler->lastOp < 0 || compiler->jumpTarget == chunk->code.count) {
        return OP_COUNT;
    }
    return (OpCode)chunk->code.values[compiler->lastOp];
}

// Whether the code so far ends with an OP_CONSTANT of a number that starts at
// [offset]: the value on top of the stack is that constant.
static bool endsWithNumber(Compiler *compiler, int offset, Number *number) {
    if (NOX_NO_OPTIMIZE) {
        return false;  // Nothing is folded.
    }
    if (offset != compiler->lastOp || endingOp(compiler) != OP_CONSTANT) {
        return false;
    }
    const Chunk *chunk = &compiler->function->chunk;
    Value constant = chunk->constants.values[constantAt(chunk, offset)];
    if (!IS_NUMBER(constant)) {
        return false;
    }
    *number = AS_NUMBER(constant);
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
        if (constantAt(chunk, offset + i * 3) == chunk->constants.count - 1) {
            chunk->constants.count--;
        }
    }
    noxTruncateChunk(chunk, offset);
    adjustSlots(compiler, -pushed);

    emitConstantAtLine(compiler, NUMBER_VAL(number), line);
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
    left = AS_NUMBER(chunk->constants.values[constantAt(chunk, leftStart)]);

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

    // A number constant that is all of the operand.
    Number number;
    if (endsWithNumber(compiler, rightStart, &number)) {
        chunk->code.values[rightStart] = (uint8_t)fused;
        // Errors are reported at the operator, as without the fusion.
        noxSetChunkLine(compiler->vm, chunk, rightStart, line);
        adjustSlots(compiler, -1);  // The constant is no longer pushed.
        return;
    }

    emitOpAtLine(compiler, op, line);
}

static void emitLoop(Compiler *compiler, int loopStart) {
    emitOp(compiler, OP_LOOP);

    int offset = compiler->function->chunk.code.count - loopStart + 2;

    if (offset > UINT16_MAX) {
        syntaxError(compiler->parser, "Too much code to loop back");
    }

    emitShort(compiler, (uint16_t)offset);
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

static Local *newLocal(Compiler *compiler, int depth) {
    Local *local = &compiler->locals[compiler->localCount++];
    memset(local, 0, sizeof(*local));
    local->depth = depth;
    local->info = -1;
    local->import = -1;
    local->name = -1;
    return local;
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
    compiler->lastOp = -1;
    compiler->jumpTarget = -1;
    compiler->tryDepth = 0;
    compiler->isDefer = false;
    compiler->bodyStart = false;
    compiler->isInit = false;
    compiler->classId = -1;
    enterNesting(parser, FUNCTION_NESTING);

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

    newLocal(compiler, 0)->identifier.chars = "";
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

// The text from the token [first] to the last one read, for a check.
static CheckPlace placeFrom(Parser *parser, Token *first) {
    CheckPlace place = placeOf(parser, first);
    CheckPlace last = placeOf(parser, &parser->previous);
    if (place.offset >= 0 && last.offset >= place.offset) {
        place.length = last.offset + last.length - place.offset;
    }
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
    noxCheckWarn(compiler->vm, NOX_CHECK_SAME_SCRIPT, placeOf(compiler->parser, &local->identifier), "'%.*s' is never used.", local->identifier.length, local->identifier.chars);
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
    bool reachable = endingOp(compiler) != OP_RETURN;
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

    leaveNesting(compiler->parser, FUNCTION_NESTING);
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

// What a compound assignment operator such as `+=` does before it assigns,
// or NO_OPERATOR for any other token.
static OpCode compoundOpOf(TokenType type) {
    const ParseRule *rule = getRule(type);
    return rule->prefix == NULL && rule->infix == NULL ? rule->op : NO_OPERATOR;
}

// Consumes a compound assignment operator and returns what it does, or
// NO_OPERATOR (consuming nothing) when the next token is not one.
static OpCode matchCompoundAssign(Parser *parser) {
    OpCode op = compoundOpOf(parser->current.type);
    if (op != NO_OPERATOR) {
        advance(parser);
    }
    return op;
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

    if (canAssign && !isStoreTarget(compiler) && noxAssigns(compiler->parser->current.type)) {
        syntaxErrorAtCurrent(compiler->parser, "Cannot resolve assignment");
    }
}

// A value. An assignment is none: it is a statement of its own.
static void expression(Compiler *compiler) {
    parsePrecedence(compiler, PREC_OR);
    if (noxAssigns(compiler->parser->current.type)) {
        syntaxErrorAtCurrent(compiler->parser, "Cannot assign inside an expression; '==' compares");
    }
}

static void group(Compiler *compiler, bool canAssign) {
    expression(compiler);
    consume(compiler->parser, TOKEN_RIGHT_PAREN, "Expect right paren ')' after expression");
}

static void nameLocal(Compiler *compiler, Local *local, Token identifier) {
    local->identifier = identifier;
    if (compiler->vm->check != NULL) {
        CheckPlace place = placeOf(compiler->parser, &identifier);
        local->name = noxCheckName(compiler->vm, place, place);  // A declaration stands for itself.
    }
}

static void addLocal(Compiler *compiler, Token identifier) {
    if (compiler->localCount == UINT8_COUNT) {
        syntaxError(compiler->parser, "Too many variables are in scope");
        return;
    }
    nameLocal(compiler, newLocal(compiler, -1), identifier);
}

// A scope has one local of a name.
static void refuseSecond(Compiler *compiler, Token *identifier) {
    for (int i = compiler->localCount - 1; i >= 0; i--) {
        Local *local = &compiler->locals[i];
        if (local->depth != -1 && local->depth < compiler->scopeDepth) {
            break;
        }

        if (identifiersEqual(identifier, &local->identifier)) {
            syntaxError(compiler->parser, "'%.*s' is already declared in this scope", identifier->length, identifier->chars);
        }
    }
}

static void declareLocal(Compiler *compiler, Token *identifier) {
    refuseSecond(compiler, identifier);
    addLocal(compiler, *identifier);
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
                       noxArgumentsAhead(after, lexer, NULL));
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
        int args = check(parser, TOKEN_ARROW) ? noxArgumentsAhead(open, lexer, NULL) : -1;
        noxCheckSelf(compiler->vm, compiler->classId, field.chars, field.length, placeOf(parser, &field), args < 0 ? -1 : args + 1);
    }
}

// Whether what was just parsed is assigned to, in any way.
static bool isAssigned(Compiler *compiler) {
    return isStoreTarget(compiler) || noxAssigns(compiler->parser->current.type);
}

// The instructions that read and write a variable, an index or a field.
typedef struct {
    OpCode get;
    OpCode set;
    OpCode update;    // Writes what a compound assignment has made.
    int copy;         // Copies what [get] pops, so that [update] has it too; -1 for a variable.
    int operandSize;  // Bytes after each instruction: 0, 1 or 2.
    uint16_t operand;
} Target;

static void emitAccess(Compiler *compiler, OpCode op, const Target *target) {
    emitOp(compiler, op);
    if (target->operandSize == 2) {
        emitShort(compiler, target->operand);
    } else if (target->operandSize == 1) {
        emitByte(compiler, (uint8_t)target->operand);
    }
}

// Compiles a read of [target], an assignment or a compound assignment,
// whichever the next token says.
static void accessTarget(Compiler *compiler, const Target *target, bool canAssign) {
    OpCode compoundOp;
    OpCode op = target->set;
    if (canAssign && isStoreTarget(compiler)) {
        emitStoredValue(compiler);
    } else if (canAssign && match(compiler->parser, TOKEN_EQUAL)) {
        expression(compiler);
    } else if (canAssign && (compoundOp = matchCompoundAssign(compiler->parser)) != NO_OPERATOR) {
        // `x op= e` compiles to `x = x op (e)`; what x is reached by is
        // worked out only once.
        int operatorLine = compiler->parser->previous.line;
        if (target->copy >= 0) {
            emitOp(compiler, (OpCode)target->copy);
        }
        emitAccess(compiler, target->get, target);
        int rightStart = compiler->function->chunk.code.count;
        expression(compiler);
        emitBinaryOp(compiler, compoundOp, operatorLine, rightStart);
        op = target->update;
    } else {
        emitAccess(compiler, target->get, target);
        return;
    }

    emitAccess(compiler, op, target);
}

static void variableLiteral(Compiler *compiler, bool canAssign) {
    OpCode getOp, setOp;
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
        isConstant = compiler->vm->globalInfo[arg].constant != 0;
    }

    // An assignment to a constant is caught here, before anything runs.
    if (canAssign && isAssigned(compiler)) {
        if (isConstant && isGlobal && compiler->vm->globalInfo[arg].constant < 0) {
            syntaxError(compiler->parser, "Cannot assign to '%.*s': it is built in", name.length, name.chars);
        } else if (isConstant) {
            syntaxError(compiler->parser, "Cannot assign to constant '%.*s'", name.length, name.chars);
        } else if (isGlobal) {
            compiler->vm->globalInfo[arg].assigned = true;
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
                     noxArgumentsAhead(compiler->parser->current, *compiler->parser->lexer, NULL));
    }
    if (compiler->vm->check != NULL) {
        checkUse(compiler, &name, isGlobal ? arg : -1,
                 canAssign && (isStoreTarget(compiler) || check(compiler->parser, TOKEN_EQUAL)));
        if (getOp == OP_GET_LOCAL) {
            checkSelfUse(compiler, arg);
        }
    }

    Target target = {getOp, setOp, setOp, -1, isGlobal ? 2 : 1, (uint16_t)arg};
    accessTarget(compiler, &target, canAssign);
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
    char bytes[4];
    int count = noxEncodeUtf8(point, bytes);
    for (int i = 0; i < count; i++) {
        noxWriteByteArray(vm, buffer, (uint8_t)bytes[i]);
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

// nil, true or false.
static void wordLiteral(Compiler *compiler, bool canAssign) {
    emitOp(compiler, getRule(compiler->parser->previous.type)->op);
}

// The arguments of a call after the first [count], which are on the stack
// with what is called under them, and the call. `..list` stands for the
// items of the list.
static void arguments(Compiler *compiler, int count) {
    Parser *parser = compiler->parser;
    uint32_t spread = 0;  // Which of them are lists to spread (OP_CALL_SPREAD).
    if (!check(parser, TOKEN_RIGHT_PAREN)) {
        do {
            if (match(parser, TOKEN_DOT_DOT)) {
                if (count >= 32) {
                    syntaxError(parser, "Too many arguments before '..'");
                } else {
                    spread |= (uint32_t)1 << count;
                }
            }
            expression(compiler);
            count++;
            if (count == UINT8_MAX) {
                syntaxError(parser, "Too many arguments");
            }
        } while (match(parser, TOKEN_COMMA) && !check(parser, TOKEN_RIGHT_PAREN));  // A trailing comma.
    }
    consume(parser, TOKEN_RIGHT_PAREN, "Expect right paren ')' after arguments");
    emitOp(compiler, spread == 0 ? OP_CALL : OP_CALL_SPREAD);
    emitByte(compiler, (uint8_t)count);
    if (spread != 0) {
        emitShort(compiler, (uint16_t)(spread >> 16));
        emitShort(compiler, (uint16_t)spread);
    }
    // The callee and the arguments are replaced by the result.
    adjustSlots(compiler, -count);
}

static void call(Compiler *compiler, bool canAssign) {
    arguments(compiler, 0);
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
    arguments(compiler, 1);
}

// `not a == b` reads as the opposite of `a == b` and would compare `not a`.
static void refuseCompared(Parser *parser) {
    const Token *sign = &parser->current;
    Precedence precedence = getRule(sign->type)->precedence;
    if (precedence != PREC_EQUALITY && precedence != PREC_COMPARISON) {
        return;
    }
    const char *word = sign->type == TOKEN_NOT ? " in" : "";  // `not in`.
    syntaxErrorAtCurrent(parser, "Expect 'not (a %.*s%s b)' or '(not a) %.*s%s b'",
                         sign->length, sign->chars, word, sign->length, sign->chars, word);
}

static void unary(Compiler *compiler, bool canAssign) {
    TokenType operatorType = compiler->parser->previous.type;
    int operatorLine = compiler->parser->previous.line;

    // Compile the operand.
    int operandStart = compiler->function->chunk.code.count;
    parsePrecedence(compiler, PREC_UNARY);
    if (getRule(operatorType)->op == OP_NOT) {
        refuseCompared(compiler->parser);
    }

    // A negated number constant is a constant: -1.
    Number number;
    if (operatorType == TOKEN_MINUS && endsWithNumber(compiler, operandStart, &number) && number == number) {
        foldInto(compiler, operandStart, 1, -number, operatorLine);
        return;
    }

    // (The rule of a minus tells what it does between two operands.)
    emitOpAtLine(compiler, operatorType == TOKEN_MINUS ? OP_NEGATE : getRule(operatorType)->op, operatorLine);
}

static void binary(Compiler *compiler, bool canAssign);

// Whether the token compares two operands (`in` and `is` do something else).
static bool isComparison(TokenType type) {
    return getRule(type)->infix == binary && getRule(type)->precedence == PREC_COMPARISON;
}

// Moves the value on top of the stack into the local [slot].
static void storeValue(Compiler *compiler, int slot) {
    emitOp(compiler, OP_SET_LOCAL);
    emitByte(compiler, (uint8_t)slot);
}

// `a < b <= c` is `a < b and b <= c` with every operand evaluated at most
// once. Called with the first two operands on the stack and another
// comparison operator ahead.
static void comparisonChain(Compiler *compiler, OpCode op, int operatorLine) {
    Parser *parser = compiler->parser;
    int slot = compiler->slotCount - 2;  // Of the left operand of the link.
    if (slot + 1 >= UINT8_COUNT) {
        syntaxError(parser, "Too many variables are in scope");
        slot = 0;
    }

    Jumps falseJumps;
    falseJumps.count = 0;
    for (;;) {
        // The first link that fails ends it, without evaluating the rest.
        emitOp(compiler, OP_DUP2);
        emitOpAtLine(compiler, op, operatorLine);
        addJump(compiler, &falseJumps, OP_AND, "comparisons in a chain");
        emitOp(compiler, OP_POP);

        advance(parser);
        op = getRule(parser->previous.type)->op;
        operatorLine = parser->previous.line;
        parsePrecedence(compiler, (Precedence)(PREC_COMPARISON + 1));
        if (!isComparison(parser->current.type)) {
            break;
        }

        // [a, b, c] -> [b, c]
        emitOp(compiler, OP_GET_LOCAL);
        emitByte(compiler, (uint8_t)(slot + 1));
        storeValue(compiler, slot);
        storeValue(compiler, slot + 1);
    }

    // [a, b, c] -> [b < c]
    emitOpAtLine(compiler, op, operatorLine);
    storeValue(compiler, slot);
    int endJump = emitJump(compiler, OP_JUMP);

    // [a, b, a < b] -> [a < b]
    patchJumps(compiler, &falseJumps);
    adjustSlots(compiler, 2);
    storeValue(compiler, slot);
    emitOp(compiler, OP_POP);

    patchJump(compiler, endJump);
}

// The rest do not chain: `a == b == c` and `a in b in c` would go on with the
// answer to the first two.
static void refuseChain(Parser *parser, Precedence precedence) {
    if (getRule(parser->current.type)->precedence == precedence) {
        syntaxErrorAtCurrent(parser, "Only '<', '<=', '>' and '>=' chain; join these with 'and' or put one in parentheses");
    }
}

// A list or map just made, the value on top of the stack, equals no other
// value: to ask whether it does is always a mistake.
static void refuseNew(Compiler *compiler) {
    OpCode made = endingOp(compiler);
    bool list = made == OP_NEW_LIST || made == OP_LIST_APPEND;
    if (list || made == OP_NEW_MAP || made == OP_MAP_INSERT) {
        syntaxError(compiler->parser, "A new %s equals no other; 'same(a, b)' compares what two hold", list ? "list" : "map");
    }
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
    refuseChain(compiler->parser, PREC_COMPARISON);
}

// `value in container`: whether a list has an equal item, a map the key, a
// string the piece or a range the number. `value not in container` is the
// opposite, since `not value in container` would negate the value.
static void inOperator(Compiler *compiler, bool canAssign) {
    (void)canAssign;
    Parser *parser = compiler->parser;
    refuseNew(compiler);
    bool negated = parser->previous.type == TOKEN_NOT;
    if (negated) {
        consume(parser, TOKEN_IN, "Expect 'in' after 'not'");
    }
    parsePrecedence(compiler, (Precedence)(PREC_COMPARISON + 1));
    emitOp(compiler, OP_IN);
    if (negated) {
        emitOp(compiler, OP_NOT);
    }
    refuseChain(parser, PREC_COMPARISON);
}

static void binary(Compiler *compiler, bool canAssign) {
    const ParseRule *rule = getRule(compiler->parser->previous.type);
    int operatorLine = compiler->parser->previous.line;

    if (rule->precedence == PREC_EQUALITY) {
        refuseNew(compiler);
    }

    // Where the left operand starts if it is a number constant, or -1.
    int rightStart = compiler->function->chunk.code.count;
    Number leftNumber;
    int leftStart = endsWithNumber(compiler, rightStart - 3, &leftNumber) ? rightStart - 3 : -1;

    // Compile the right operand. Power is right-associative and binds tighter
    // than unary minus on its left, but accepts one on its right: -2 ** -1.
    parsePrecedence(compiler, rule->op == OP_POWER ? PREC_UNARY : (Precedence)(rule->precedence + 1));
    if (rule->precedence == PREC_EQUALITY) {
        refuseNew(compiler);
    }

    if (rule->precedence == PREC_COMPARISON && isComparison(compiler->parser->current.type)) {
        comparisonChain(compiler, rule->op, operatorLine);
    } else if (!foldBinary(compiler, rule->op, operatorLine, leftStart, rightStart)) {
        emitBinaryOp(compiler, rule->op, operatorLine, rightStart);
    }
    if (rule->precedence <= PREC_COMPARISON) {
        refuseChain(compiler->parser, rule->precedence);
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
    emitConstant(compiler, OBJ_VAL(noxCopyString(compiler->vm, compiler->parser->previous.chars, compiler->parser->previous.length)));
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
// In a map that starts with `=` a name alone is the key and the variable
// that is its value: `[= x, y, z = 0]`.
static void mapEntry(Compiler *compiler, bool byName) {
    Parser *parser = compiler->parser;
    bool isName = isKeywordKey(parser) || check(parser, TOKEN_IDENTIFIER);
    if (isName) {
        advance(parser);
        identifierKey(compiler);
    } else {
        parsePrecedence(compiler, PREC_OR);
    }

    if (byName && isName && !check(parser, TOKEN_EQUAL)) {
        variableLiteral(compiler, false);
        if (compiler->vm->check != NULL) {
            noxCheckAlone(compiler->vm, placeOf(parser, &parser->previous));
        }
    } else {
        consume(parser, TOKEN_EQUAL, "Expect '=' after map key");
        parsePrecedence(compiler, PREC_OR);
    }
    emitOp(compiler, OP_MAP_INSERT);
}

// `[]`, `[a, b]` (lists) and `[=]`, `[= a, b]`, `[k = v]` (maps). The first
// entry decides which; entries are parsed without assignment, so `[a = 1]` is
// a map.
static void collection(Compiler *compiler, bool canAssign) {
    Parser *parser = compiler->parser;

    if (match(parser, TOKEN_EQUAL)) {
        emitOp(compiler, OP_NEW_MAP);
        while (!check(parser, TOKEN_RIGHT_BRACKET)) {
            mapEntry(compiler, true);
            if (!match(parser, TOKEN_COMMA)) {
                break;
            }
        }
        consume(parser, TOKEN_RIGHT_BRACKET, "Expect ']' after map entries");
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
            variableLiteral(compiler, false);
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
            mapEntry(compiler, false);
        } else {
            parsePrecedence(compiler, PREC_OR);
            emitOp(compiler, OP_LIST_APPEND);
        }
    }

    consume(parser, TOKEN_RIGHT_BRACKET, isMap ? "Expect ']' after map entries" : "Expect ']' after list items");
}

// With the container and key on the stack, compiles `container[key]`. The key
// could be the name of a private member: code outside the classes gets the
// instructions that refuse those. A compound assignment has read by the time
// it writes, so its key was looked at already.
static void indexAccess(Compiler *compiler, bool canAssign) {
    bool guarded = compiler->parser->classDepth == 0;
    OpCode get = guarded ? OP_GET_GUARDED : OP_GET_INDEX;
    OpCode set = guarded ? OP_SET_GUARDED : OP_SET_INDEX;
    Target target = {get, set, OP_SET_INDEX, OP_DUP2, 0, 0};
    accessTarget(compiler, &target, canAssign);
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
        if (canAssign && isAssigned(compiler)) {
            syntaxErrorAtCurrent(parser, "Cannot assign to a slice");
        }
        return;
    }

    consume(parser, TOKEN_RIGHT_BRACKET, "Expect ']' after index");
    indexAccess(compiler, canAssign);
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
    if (parser->previous.chars[0] == '_' && parser->classDepth == 0) {
        // The general instructions, which can refuse a private name.
        identifierKey(compiler);
        indexAccess(compiler, canAssign);
        return;
    }

    // The name as an operand, and two constants after it for the VM to
    // remember where it found the field (see OP_GET_FIELD).
    uint16_t name = makeIdentifierConstant(compiler, &parser->previous);
    makeConstant(compiler, NIL_VAL);
    makeConstant(compiler, NIL_VAL);
    Target target = {OP_GET_FIELD, OP_SET_FIELD, OP_SET_FIELD, OP_DUP, 2, name};
    accessTarget(compiler, &target, canAssign);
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

/* Compiler -> Names

   `[x, y]` builds a list where a value is expected, and takes one apart where
   names are declared or assigned to: each name gets one of its elements, and
   there have to be as many of them. */

// The most names one declaration or assignment can list.
#define MAX_TARGETS 16

// Names that are declared only after what comes between is compiled (the
// iterable of a loop, the default value of a parameter), and read again for
// that: a list of them here would take its room on the C stack at every level
// of nesting.
typedef struct {
    Token first;
    Lexer rest;  // Where the lexer is after the first.
    int count;
} Names;

static void namesFrom(Parser *parser, Names *names) {
    names->first = parser->current;
    names->rest = *parser->lexer;
    names->count = 0;
}

static void readName(Parser *parser, Names *names) {
    consume(parser, TOKEN_IDENTIFIER, "Expect identifier");
    names->count++;
}

// `[x, y]` from after its left bracket on.
static void readNamesInBrackets(Parser *parser, Names *names) {
    do {
        readName(parser, names);
    } while (match(parser, TOKEN_COMMA));
    consume(parser, TOKEN_RIGHT_BRACKET, "Expect right bracket ']' after the names");
}

// Declares the names as locals, for the values on top of the stack. (None
// after a mistake among them.)
static void declareNames(Compiler *compiler, const Names *names) {
    Token name = names->first;
    Lexer lexer = names->rest;
    for (int i = 0; i < names->count && !compiler->parser->panic; i++) {
        while (name.type != TOKEN_IDENTIFIER) {
            name = noxLexToken(&lexer);  // Past a comma or a bracket.
        }
        declareLocal(compiler, &name);
        markInitialized(compiler);
        name = noxLexToken(&lexer);
    }
}

// Puts the [count] elements of the list on top of the stack in its place.
static void emitUnpack(Compiler *compiler, int count) {
    emitOp(compiler, OP_UNPACK);
    emitByte(compiler, (uint8_t)count);
    adjustSlots(compiler, count - 1);
}

/* Compiler -> Conditional expressions */

// `value }`: the one expression in the braces of [what], after the left one.
static void valueInBraces(Compiler *compiler, const char *what) {
    Parser *parser = compiler->parser;
    if (check(parser, TOKEN_RIGHT_BRACE)) {
        syntaxErrorAtCurrent(parser, "Expect expression: %s needs a value", what);
        return;
    }
    expression(compiler);
    if (check(parser, TOKEN_SEMICOLON)) {
        syntaxErrorAtCurrent(parser, "Expect no semicolon ';': %s is a single expression", what);
        return;
    }
    consume(parser, TOKEN_RIGHT_BRACE, "Expect right brace '}' after expression");
}

static void branchValue(Compiler *compiler) { valueInBraces(compiler, "a branch of a conditional expression"); }

// After an `else`: whether a block is what follows, just past its brace. If
// not, it is another statement or expression of the kind that [word] starts,
// just past that word.
static bool elseBlock(Parser *parser, TokenType word) {
    if (match(parser, word)) {
        return false;
    }
    consume(parser, TOKEN_LEFT_BRACE, "Expect left brace '{' after 'else'");
    return true;
}

// `if condition { value } else { value }` where an expression is expected.
// Without an else the value is nil when the condition does not hold.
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

    if (!match(parser, TOKEN_ELSE)) {
        emitOp(compiler, OP_NIL);
    } else if (elseBlock(parser, TOKEN_IF)) {
        branchValue(compiler);
    } else {
        ifExpr(compiler, false);
    }

    patchJump(compiler, elseJump);
    leaveNesting(parser, 1);
}

static void blockStmt(Compiler *compiler);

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
// The jumps to the end go to [ends].
static void matchCases(Compiler *compiler, bool hasSubject, int subject, bool asValue, Jumps *ends) {
    Parser *parser = compiler->parser;
    ends->count = 0;
    int caseCount = 0;

    while (!check(parser, TOKEN_RIGHT_BRACE) && !check(parser, TOKEN_EOF)) {
        caseCount++;

        Jumps bodyJumps;
        bodyJumps.count = 0;
        int nextJump = -1;

        for (;;) {
            if (hasSubject) {
                emitOp(compiler, OP_GET_LOCAL);
                emitByte(compiler, (uint8_t)subject);
            }
            expression(compiler);
            if (hasSubject) {
                refuseNew(compiler);
                emitOp(compiler, OP_EQUAL);
            }

            if (!match(parser, TOKEN_COMMA)) {
                nextJump = emitJump(compiler, OP_AND);
                break;
            }
            addJump(compiler, &bodyJumps, OP_OR, "values in case");
            emitOp(compiler, OP_POP);
        }

        consume(parser, TOKEN_LEFT_BRACE, "Expect left brace '{' after case value");

        patchJumps(compiler, &bodyJumps);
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

        addJump(compiler, ends, OP_JUMP, "cases in match");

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

    Jumps ends;
    matchCases(compiler, hasSubject, subject, true, &ends);

    if (!match(parser, TOKEN_ELSE)) {
        emitOp(compiler, OP_NIL);  // No case matched.
    } else if (elseBlock(parser, TOKEN_MATCH)) {
        branchValue(compiler);
    } else {
        matchExpr(compiler, false);
    }
    if (hasSubject) {
        storeValue(compiler, subject);
    }

    patchJumps(compiler, &ends);
    leaveNesting(parser, 1);
}

// The three parts a loop over an iterable is made of, as a statement and
// as an expression (see forInStmt for the code they add up to).

// The iterable after the `in` and the place the loop has come to in it, in
// two hidden locals. Gives the slot of the first.
static int iterable(Compiler *compiler) {
    expression(compiler);
    addHiddenLocal(compiler);
    int slot = compiler->localCount - 1;
    emitConstant(compiler, NUMBER_VAL(0));
    addHiddenLocal(compiler);
    return slot;
}

// `if condition {` after the iterable, or only the brace: an element for
// which the condition does not hold is passed over. Gives the jump over the
// body to patch, or -1.
static int loopFilter(Compiler *compiler) {
    Parser *parser = compiler->parser;
    if (!match(parser, TOKEN_IF)) {
        consume(parser, TOKEN_LEFT_BRACE, "Expect left brace '{' after iterable");
        return -1;
    }
    expression(compiler);
    consume(parser, TOKEN_LEFT_BRACE, "Expect left brace '{' after condition");
    return emitJump(compiler, OP_JUMP_IF_FALSE);
}

// Where the body of a loop ends: closes the scope of its variables.
static void endLoopBody(Compiler *compiler, int skipJump) {
    if (skipJump >= 0) {
        patchJump(compiler, skipJump);
    }
    closeScope(compiler);
}

// The variables of a loop over an iterable: `for value in`, `for key, value
// in`, or with a value that is taken apart, `for [x, y] in` and `for key, [x,
// y] in`.
typedef struct {
    Names names;
    int inBrackets;  // How many of the names, at the end, stand in brackets.
} LoopVariables;

// How many values of the iterable they are for: 1 or 2.
static int loopValues(const LoopVariables *variables) { return variables->names.count - variables->inBrackets + (variables->inBrackets > 0 ? 1 : 0); }

// OP_FOR_ITER: pushes the next element of the iterable in [slot] (or its key
// and value), or jumps. Gives the place of its jump, to patch.
static int emitForIter(Compiler *compiler, int slot, const LoopVariables *variables) {
    emitOp(compiler, OP_FOR_ITER);
    emitByte(compiler, (uint8_t)slot);
    emitByte(compiler, (uint8_t)loopValues(variables));
    int jump = compiler->function->chunk.code.count;
    emitShort(compiler, 0xffff);
    return jump;
}

// Opens the scope of the body, with what OP_FOR_ITER pushed (and OP_UNPACK
// took apart) as its first locals.
static void declareLoopVariables(Compiler *compiler, const LoopVariables *variables) {
    openScope(compiler);
    adjustSlots(compiler, loopValues(variables));
    if (variables->inBrackets > 0) {
        emitUnpack(compiler, variables->inBrackets);
    }
    declareNames(compiler, &variables->names);
}

// The variables of a loop, read up to the iterable. False, with nothing read,
// if it is no loop over an iterable: it goes on while a condition holds.
static bool readLoopVariables(Parser *parser, LoopVariables *variables) {
    if (!noxGoesThrough(*parser->lexer, parser->current)) {
        return false;
    }

    namesFrom(parser, &variables->names);
    variables->inBrackets = 0;
    bool more = true;
    if (check(parser, TOKEN_IDENTIFIER)) {
        readName(parser, &variables->names);
        more = match(parser, TOKEN_COMMA);
    }
    if (more && match(parser, TOKEN_LEFT_BRACKET)) {
        int before = variables->names.count;
        readNamesInBrackets(parser, &variables->names);
        variables->inBrackets = variables->names.count - before;
    } else if (more) {
        readName(parser, &variables->names);
    }
    consume(parser, TOKEN_IN, "Expect 'in' after loop variables");
    return true;
}

// `for name in iterable { value }` where an expression is expected: a new
// list of the body's value in each iteration, or with `if condition` before
// the brace in those where it holds.
//
// The loop needs real local variables, and a local's index is its stack slot.
// In the middle of an expression there may be temporaries on the stack, and
// declared variables whose initializer this is: the temporaries are covered
// by hidden locals for the duration and the pending variables set aside.
//
//         OP_NEW_LIST              (hidden local: the result)
//         <iterable>, <0>          (hidden locals)
//         OP_FOR_ITER exit
//   body: <condition>, OP_JUMP_IF_FALSE skip
//         OP_GET_LOCAL list
//         <value>
//         OP_LIST_APPEND, OP_POP
//   skip: <pop loop variables>
//         OP_FOR_ITER exit
//         OP_LOOP body
//   exit: <pop iterable and position>
static void forExpr(Compiler *compiler, bool canAssign) {
    (void)canAssign;
    Parser *parser = compiler->parser;

    LoopVariables variables;
    if (!readLoopVariables(parser, &variables)) {
        syntaxErrorAtCurrent(parser, "Expect 'name in': a for expression goes through something");
        return;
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
    if (padCount < 0 || compiler->slotCount + 3 + variables.names.count > UINT8_COUNT) {
        syntaxError(parser, "Too many variables are in scope");
        padCount = 0;
    }

    openScope(compiler);
    for (int i = 0; i < padCount; i++) {
        addHiddenLocal(compiler);
    }

    emitOp(compiler, OP_NEW_LIST);
    addHiddenLocal(compiler);

    int listSlot = compiler->localCount - 1;

    openScope(compiler);
    int iterableSlot = iterable(compiler);
    int emptyJump = emitForIter(compiler, iterableSlot, &variables);

    int bodyStart = compiler->function->chunk.code.count;
    declareLoopVariables(compiler, &variables);
    int skipJump = loopFilter(compiler);
    if (check(parser, TOKEN_IF) && !noxElseAhead(*parser->lexer)) {
        // Every other time the value would be nil.
        syntaxErrorAtCurrent(parser, "Expect 'else': what filters stands in the head, 'for n in list if n > 2 { n }'");
    }
    emitOp(compiler, OP_GET_LOCAL);
    emitByte(compiler, (uint8_t)listSlot);
    valueInBraces(compiler, "the body of a for expression");
    emitOp(compiler, OP_LIST_APPEND);
    emitOp(compiler, OP_POP);
    endLoopBody(compiler, skipJump);

    int exitJump = emitForIter(compiler, iterableSlot, &variables);
    emitLoop(compiler, bodyStart);

    patchJump(compiler, exitJump);
    patchJump(compiler, emptyJump);
    closeScope(compiler);

    // The list stays on the stack as the value; the temporaries below it
    // were never this scope's to pop.
    compiler->scopeDepth--;
    compiler->localCount -= padCount + 1;
    while (pendingCount > 0) {
        compiler->locals[compiler->localCount++] = pending[--pendingCount];
    }
}

// What each token does in an expression, in the order of TokenType.
static const ParseRule rules[] = {
    {group, call, PREC_CALL, NO_OPERATOR},              // TOKEN_LEFT_PAREN
    {NULL, NULL, PREC_NONE, NO_OPERATOR},               // TOKEN_RIGHT_PAREN
    {NULL, NULL, PREC_NONE, NO_OPERATOR},               // TOKEN_LEFT_BRACE
    {NULL, NULL, PREC_NONE, NO_OPERATOR},               // TOKEN_RIGHT_BRACE
    {collection, subscript, PREC_CALL, NO_OPERATOR},    // TOKEN_LEFT_BRACKET
    {NULL, NULL, PREC_NONE, NO_OPERATOR},               // TOKEN_RIGHT_BRACKET
    {NULL, NULL, PREC_NONE, NO_OPERATOR},               // TOKEN_COMMA
    {NULL, dot, PREC_CALL, NO_OPERATOR},                // TOKEN_DOT
    {NULL, binary, PREC_TERM, OP_CONCAT},               // TOKEN_DOT_DOT
    {unary, NULL, PREC_NONE, OP_LENGTH},                // TOKEN_HASHTAG
    {unary, binary, PREC_TERM, OP_SUBTRACT},            // TOKEN_MINUS
    {NULL, binary, PREC_TERM, OP_ADD},                  // TOKEN_PLUS
    {NULL, NULL, PREC_NONE, NO_OPERATOR},               // TOKEN_SEMICOLON
    {NULL, NULL, PREC_NONE, NO_OPERATOR},               // TOKEN_COLON
    {NULL, method, PREC_CALL, NO_OPERATOR},             // TOKEN_ARROW
    {unary, NULL, PREC_NONE, OP_BIT_NOT},               // TOKEN_TILDE
    {NULL, binary, PREC_FACTOR, OP_DIVIDE},             // TOKEN_SLASH
    {NULL, binary, PREC_FACTOR, OP_MULTIPLY},           // TOKEN_STAR
    {unary, NULL, PREC_NONE, OP_NOT},                   // TOKEN_BANG
    {unary, inOperator, PREC_COMPARISON, OP_NOT},       // TOKEN_NOT
    {NULL, binary, PREC_EQUALITY, OP_NOT_EQUAL},        // TOKEN_BANG_EQUAL
    {NULL, binary, PREC_EQUALITY, OP_EQUAL},            // TOKEN_EQUAL_EQUAL
    {NULL, binary, PREC_COMPARISON, OP_GREATER},        // TOKEN_GREATER
    {NULL, binary, PREC_COMPARISON, OP_GREATER_EQUAL},  // TOKEN_GREATER_EQUAL
    {NULL, binary, PREC_COMPARISON, OP_LESS},           // TOKEN_LESS
    {NULL, binary, PREC_COMPARISON, OP_LESS_EQUAL},     // TOKEN_LESS_EQUAL
    {NULL, binary, PREC_BIT_AND, OP_BIT_AND},           // TOKEN_AMP
    {NULL, logicalAnd, PREC_AND, NO_OPERATOR},          // TOKEN_AMP_AMP
    {NULL, binary, PREC_BIT_OR, OP_BIT_OR},             // TOKEN_PIPE
    {NULL, logicalOr, PREC_OR, NO_OPERATOR},            // TOKEN_PIPE_PIPE
    {NULL, binary, PREC_FACTOR, OP_MODULO},             // TOKEN_PERCENT
    {NULL, binary, PREC_POWER, OP_POWER},               // TOKEN_STAR_STAR
    {NULL, binary, PREC_BIT_XOR, OP_BIT_XOR},           // TOKEN_CARET
    {NULL, binary, PREC_SHIFT, OP_SHIFT_LEFT},          // TOKEN_LESS_LESS
    {NULL, binary, PREC_SHIFT, OP_SHIFT_RIGHT},         // TOKEN_GREATER_GREATER
    {NULL, binary, PREC_FACTOR, OP_INT_DIVIDE},         // TOKEN_BACKSLASH
    {NULL, NULL, PREC_NONE, NO_OPERATOR},               // TOKEN_EQUAL
    {NULL, NULL, PREC_NONE, OP_ADD},                    // TOKEN_PLUS_EQUAL
    {NULL, NULL, PREC_NONE, OP_SUBTRACT},               // TOKEN_MINUS_EQUAL
    {NULL, NULL, PREC_NONE, OP_MULTIPLY},               // TOKEN_STAR_EQUAL
    {NULL, NULL, PREC_NONE, OP_DIVIDE},                 // TOKEN_SLASH_EQUAL
    {NULL, NULL, PREC_NONE, OP_MODULO},                 // TOKEN_PERCENT_EQUAL
    {NULL, NULL, PREC_NONE, OP_INT_DIVIDE},             // TOKEN_BACKSLASH_EQUAL
    {NULL, NULL, PREC_NONE, OP_POWER},                  // TOKEN_STAR_STAR_EQUAL
    {NULL, NULL, PREC_NONE, OP_CONCAT},                 // TOKEN_DOT_DOT_EQUAL
    {NULL, NULL, PREC_NONE, OP_BIT_AND},                // TOKEN_AMP_EQUAL
    {NULL, NULL, PREC_NONE, OP_BIT_OR},                 // TOKEN_PIPE_EQUAL
    {NULL, NULL, PREC_NONE, OP_BIT_XOR},                // TOKEN_CARET_EQUAL
    {NULL, NULL, PREC_NONE, OP_SHIFT_LEFT},             // TOKEN_LESS_LESS_EQUAL
    {NULL, NULL, PREC_NONE, OP_SHIFT_RIGHT},            // TOKEN_GREATER_GREATER_EQUAL
    {variableLiteral, NULL, PREC_NONE, NO_OPERATOR},    // TOKEN_IDENTIFIER
    {stringLiteral, NULL, PREC_NONE, NO_OPERATOR},      // TOKEN_STRING
    {interpolation, NULL, PREC_NONE, NO_OPERATOR},      // TOKEN_INTERPOLATION
    {numberLiteral, NULL, PREC_NONE, NO_OPERATOR},      // TOKEN_NUMBER
    {NULL, logicalAnd, PREC_AND, NO_OPERATOR},          // TOKEN_AND
    {NULL, NULL, PREC_NONE, NO_OPERATOR},               // TOKEN_ELSE
    {wordLiteral, NULL, PREC_NONE, OP_FALSE},           // TOKEN_FALSE
    {forExpr, NULL, PREC_NONE, NO_OPERATOR},            // TOKEN_FOR
    {funLiteral, NULL, PREC_NONE, NO_OPERATOR},         // TOKEN_FUN
    {ifExpr, NULL, PREC_NONE, NO_OPERATOR},             // TOKEN_IF
    {wordLiteral, NULL, PREC_NONE, OP_NIL},             // TOKEN_NIL
    {NULL, logicalOr, PREC_OR, NO_OPERATOR},            // TOKEN_OR
    {NULL, NULL, PREC_NONE, NO_OPERATOR},               // TOKEN_RETURN
    {wordLiteral, NULL, PREC_NONE, OP_TRUE},            // TOKEN_TRUE
    {NULL, NULL, PREC_NONE, NO_OPERATOR},               // TOKEN_VAR
    {NULL, NULL, PREC_NONE, NO_OPERATOR},               // TOKEN_DEF
    {NULL, NULL, PREC_NONE, NO_OPERATOR},               // TOKEN_BREAK
    {NULL, NULL, PREC_NONE, NO_OPERATOR},               // TOKEN_CONTINUE
    {matchExpr, NULL, PREC_NONE, NO_OPERATOR},          // TOKEN_MATCH
    {NULL, inOperator, PREC_COMPARISON, NO_OPERATOR},   // TOKEN_IN
    {NULL, NULL, PREC_NONE, NO_OPERATOR},               // TOKEN_TRY
    {NULL, NULL, PREC_NONE, NO_OPERATOR},               // TOKEN_DEFER
    {NULL, NULL, PREC_NONE, NO_OPERATOR},               // TOKEN_IMPORT
    {NULL, NULL, PREC_NONE, NO_OPERATOR},               // TOKEN_CLASS
    {NULL, isOperator, PREC_COMPARISON, NO_OPERATOR},   // TOKEN_IS
    {yield, NULL, PREC_NONE, NO_OPERATOR},              // TOKEN_YIELD
    {NULL, NULL, PREC_NONE, NO_OPERATOR},               // TOKEN_ERROR
    {NULL, NULL, PREC_NONE, NO_OPERATOR},               // TOKEN_EOF
};

static const ParseRule *getRule(TokenType type) {
    return &rules[type];
}

/* Compiler -> Statements */

// Tells a check about an expression at [place] whose value is dropped, when
// it does nothing else: it does not end in a call or a yield, `x * 2;` or
// `a == b;`. [isBody]: it is all the function does.
static void checkDropped(Compiler *compiler, CheckPlace place, bool isBody) {
    OpCode last = (OpCode)compiler->function->chunk.code.values[compiler->lastOp];
    bool acts = last == OP_CALL || last == OP_CALL_SPREAD || last == OP_YIELD;
    if (compiler->vm->check == NULL || compiler->parser->hadError || acts) {
        return;
    }
    noxCheckWarn(compiler->vm, NOX_CHECK_SAME_SCRIPT, place, "This value is never used%s.",
                 isBody ? ": without its ';' the function returns it" : "");
}

// An assignment, which leaves nothing on the stack, or an expression, whose
// value is dropped. [bodyStart]: this is the first thing in the body of a
// function. If the body ends right after the expression, with no semicolon,
// the function returns its value: `fun (x) { x * 2 }`.
static void exprStmt(Compiler *compiler, bool bodyStart) {
    Parser *parser = compiler->parser;
    Token first = parser->current;
    int slotCount = compiler->slotCount;
    parsePrecedence(compiler, PREC_ASSIGNMENT);
    bool hasValue = compiler->slotCount > slotCount;
    if (hasValue && bodyStart && check(parser, TOKEN_RIGHT_BRACE)) {
        if (compiler->isInit) {
            // Nothing is out of step: the body ends here as it should.
            syntaxErrorAtCurrent(parser, "Cannot return a value from 'init'");
            parser->panic = false;
        }
        emitReturnOp(compiler);
        return;
    }
    CheckPlace place = placeFrom(parser, &first);
    consume(parser, TOKEN_SEMICOLON, hasValue ? "Expect semicolon ';' after expression" : "Expect semicolon ';' after assignment");
    if (hasValue) {
        checkDropped(compiler, place, bodyStart && check(parser, TOKEN_RIGHT_BRACE));
        emitOp(compiler, OP_POP);
    }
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
    while (!parser->panic && !check(parser, end) && !check(parser, TOKEN_EOF)) {
        if (check(parser, TOKEN_RIGHT_BRACE) && parser->hadError) {
            advance(parser);  // Too many after what was wrong before, at the top level.
            continue;
        }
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
        noxCheckWarn(compiler->vm, NOX_CHECK_SAME_SCRIPT, placeFrom(parser, &unreachable), "Unreachable code after '%.*s'.", leaving.length,
                     leaving.chars);
    }
}

static void block(Compiler *compiler) { statements(compiler, TOKEN_RIGHT_BRACE); }

static void blockStmt(Compiler *compiler) {
    openScope(compiler);
    block(compiler);
    consume(compiler->parser, TOKEN_RIGHT_BRACE, "Unterminated block");
    closeScope(compiler);
}

// For a check: tells it what the module being compiled returns here, if
// that is plain to see: nothing, or a map written out with names for keys,
// `return [area = area, sides = 4];` or `return [= area, sides = 4];`. Looks
// ahead and consumes nothing.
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
    bool byName = token.type == TOKEN_EQUAL;
    if (byName) {
        token = noxLexToken(&lexer);
    }
    bool known = byName || token.type != TOKEN_RIGHT_BRACKET;  // [] is a list.
    while (known && token.type != TOKEN_RIGHT_BRACKET) {
        Token key = token;
        token = noxLexToken(&lexer);
        bool alone = byName && key.type == TOKEN_IDENTIFIER && token.type != TOKEN_EQUAL;
        known = alone || ((key.type == TOKEN_IDENTIFIER || isKeyword(key)) && token.type == TOKEN_EQUAL);
        if (!known) {
            break;
        }

        // The value, when it is a name alone: `area = area`, or the key.
        Lexer after = lexer;
        Token value = alone ? key : noxLexToken(&after);
        TokenType next = alone ? token.type : noxLexToken(&after).type;
        bool named = value.type == TOKEN_IDENTIFIER && (next == TOKEN_COMMA || next == TOKEN_RIGHT_BRACKET);
        noxCheckExport(vm, key.chars, key.length, placeOf(compiler->parser, &key), named ? value.chars : NULL, value.length, alone);

        if (!alone) {
            // Past the value, to the comma or the bracket that ends it.
            token = noxLexToken(&lexer);
            Skim ahead = noxSkimFrom(lexer, token, TOKEN_EQUAL);
            while (noxSkim(&ahead) && !noxSkimAt(&ahead, TOKEN_COMMA)) {
                noxSkimOn(&ahead);
            }
            token = ahead.token;
            lexer = ahead.lexer;
        }
        if (token.type != TOKEN_COMMA) {
            break;
        }
        token = noxLexToken(&lexer);  // The next key, or the bracket after a trailing comma.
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
        expression(compiler);
        if (check(compiler->parser, TOKEN_COMMA)) {
            syntaxErrorAtCurrent(compiler->parser, "Expect one value: 'return [a, b];' returns several in a list");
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

    if (elseBlock(compiler->parser, TOKEN_IF)) {
        blockStmt(compiler);
    } else {
        ifStmt(compiler);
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

// Compiles what follows a `break` or a `continue`.
static void leaveLoopStmt(Compiler *compiler, bool breaks) {
    const char *word = breaks ? "break" : "continue";
    Loop *loop = compiler->loop;
    if (loop == NULL) {
        syntaxError(compiler->parser, "Cannot use '%s' outside of a loop", word);
        return;
    }
    consume(compiler->parser, TOKEN_SEMICOLON,
            breaks ? "Expect semicolon ';' after 'break'" : "Expect semicolon ';' after 'continue'");

    // The deferred blocks first: they are kept in locals.
    leaveHandlers(compiler, loop->tryDepth);
    discardLocals(compiler, loop->scopeDepth);
    addJump(compiler, breaks ? &loop->breaks : &loop->continues, OP_JUMP, breaks ? "breaks in loop" : "continues in loop");
}

// The loop [loop] is the innermost one from here on.
static void enterLoop(Compiler *compiler, Loop *loop) {
    loop->enclosing = compiler->loop;
    loop->scopeDepth = compiler->scopeDepth;
    loop->breaks.count = 0;
    loop->continues.count = 0;
    loop->tryDepth = compiler->tryDepth;
    compiler->loop = loop;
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
static void forInStmt(Compiler *compiler, const LoopVariables *variables);

static void forStmt(Compiler *compiler) {
    Parser *parser = compiler->parser;
    int forLine = parser->previous.line;
    int loopStart = compiler->function->chunk.code.count;

    LoopVariables variables;
    if (readLoopVariables(parser, &variables)) {
        forInStmt(compiler, &variables);
        return;
    }

    Loop loop;
    enterLoop(compiler, &loop);

    if (match(parser, TOKEN_LEFT_BRACE)) {
        emitOp(compiler, OP_TRUE);  // Goes on until a break.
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

    patchJumps(compiler, &loop.continues);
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
        if (elseBlock(parser, TOKEN_FOR)) {
            blockStmt(compiler);
        } else {
            forStmt(compiler);
        }

        patchJump(compiler, endJump);
    }

    // A break skips the pop above (the condition is not on the stack inside
    // the body) and the else branch (the body ran).
    patchJumps(compiler, &loop.breaks);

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
// for key, value in iterable if condition { body } else { ... }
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
//
// With a condition the loop may go through all without running the body, so
// for the else branch a third hidden local tells whether it ran:
//
//         <iterable>, <0>
//         OP_FALSE                 (hidden local: the body has run)
//         OP_FOR_ITER exit
//   body: <condition>
//         OP_JUMP_IF_FALSE skip
//         OP_TRUE, OP_SET_LOCAL
//         <body>
//   skip: <pop loop variables>     (continue lands here)
//         OP_FOR_ITER exit
//         OP_LOOP body
//   exit: OP_JUMP_IF_FALSE else    (break lands here)
//         ...                      (as above)
static void forInStmt(Compiler *compiler, const LoopVariables *variables) {
    Parser *parser = compiler->parser;

    openScope(compiler);
    int iterableSlot = iterable(compiler);
    bool tellsRun = check(parser, TOKEN_IF) && noxElseAhead(*parser->lexer);
    if (tellsRun) {
        emitOp(compiler, OP_FALSE);
        addHiddenLocal(compiler);
    }

    Loop loop;
    enterLoop(compiler, &loop);

    int elseJump = emitForIter(compiler, iterableSlot, variables);

    int bodyStart = compiler->function->chunk.code.count;
    declareLoopVariables(compiler, variables);
    int skipJump = loopFilter(compiler);
    if (tellsRun) {
        emitOp(compiler, OP_TRUE);
        storeValue(compiler, iterableSlot + 2);
    }
    blockStmt(compiler);
    endLoopBody(compiler, skipJump);

    // continue already popped the loop variables.
    patchJumps(compiler, &loop.continues);
    emitLine(compiler, variables->names.first.line);

    int exitJump = emitForIter(compiler, iterableSlot, variables);
    emitLoop(compiler, bodyStart);

    // Breaks land here too, with only the hidden locals left; so does an
    // empty iterable when there is no else branch.
    bool hasElse = check(parser, TOKEN_ELSE);
    patchJump(compiler, exitJump);
    if (!hasElse || tellsRun) {
        patchJump(compiler, elseJump);
    }
    patchJumps(compiler, &loop.breaks);
    compiler->loop = loop.enclosing;
    if (tellsRun) {
        elseJump = emitJump(compiler, OP_JUMP_IF_FALSE);
        compiler->localCount--;
    }
    closeScope(compiler);

    if (hasElse) {
        advance(parser);  // The 'else'.
        int endJump = emitJump(compiler, OP_JUMP);

        patchJump(compiler, elseJump);
        adjustSlots(compiler, 2);
        emitOp(compiler, OP_POP);
        emitOp(compiler, OP_POP);

        if (elseBlock(parser, TOKEN_FOR)) {
            blockStmt(compiler);
        } else {
            forStmt(compiler);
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

    // The subject lives in a hidden local.
    bool hasSubject = !check(parser, TOKEN_LEFT_BRACE);
    openScope(compiler);
    int subject = 0;
    if (hasSubject) {
        expression(compiler);
        addHiddenLocal(compiler);
        subject = compiler->localCount - 1;
    }

    consume(parser, TOKEN_LEFT_BRACE, "Expect left brace '{' after match subject");

    Jumps ends;
    matchCases(compiler, hasSubject, subject, false, &ends);

    if (match(parser, TOKEN_ELSE)) {
        if (elseBlock(parser, TOKEN_MATCH)) {
            blockStmt(compiler);
        } else {
            matchStmt(compiler);
        }
    }

    patchJumps(compiler, &ends);

    closeScope(compiler);  // Pops the subject.
}

static uint16_t declareVariable(Compiler *compiler, Token *identifier) {
    // Global variables are implicitly declared.
    if (compiler->scopeDepth == 0) {
        uint16_t slot = globalSlot(compiler, identifier);
        VM *vm = compiler->vm;
        // A constant cannot be declared again, by this script or once it has
        // its value. (One whose script never ran can.)
        if (vm->globalInfo[slot].constant != 0 &&
            (vm->globalInfo[slot].constant == vm->compilations || !IS_UNDEFINED(vm->globalValues.values[slot]))) {
            if (vm->globalInfo[slot].constant < 0) {
                syntaxError(compiler->parser, "'%.*s' is built in and cannot be declared again", identifier->length, identifier->chars);
            } else {
                syntaxError(compiler->parser, "Constant '%.*s' is already defined", identifier->length, identifier->chars);
            }
        } else if (vm->globalInfo[slot].declared == vm->compilations) {
            // Twice in one script is a mistake; a later script (or a line
            // typed into the REPL) may declare the name again.
            syntaxError(compiler->parser, "'%.*s' is already declared in this script", identifier->length, identifier->chars);
        }
        vm->globalInfo[slot].declared = vm->compilations;
        if (vm->check != NULL) {
            noxCheckGlobalDeclaration(vm, slot);
            noxCheckGlobalDeclared(vm, slot, placeOf(compiler->parser, identifier));
        }
        return slot;
    }

    declareLocal(compiler, identifier);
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
        if (vm->globalInfo[slot].assigned) {
            syntaxError(parser, "Cannot make '%.*s' a constant: it is assigned to elsewhere", name->length, name->chars);
        }
        vm->globalInfo[slot].constant = vm->compilations;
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
        if (vm->globalInfo[slot].imported && vm->globalInfo[slot].constant != vm->compilations) {
            vm->globalInfo[slot].constant = 0;
        }
    }
    uint16_t global = declareVariable(compiler, &name);
    fixVariable(compiler, global, &name);  // The module, for as long as the name is there.
    if (compiler->scopeDepth == 0) {
        compiler->vm->globalInfo[global].imported = true;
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


// The left side of a declaration or an assignment. Each value on the right is
// for a name there (or another target), or for a `[x, y]` that takes it apart.
typedef struct {
    int names;                        // How many there are in all.
    int values;                       // How many values they are for.
    uint8_t inBrackets[MAX_TARGETS];  // For each value how many names in brackets, or 0.
    bool unpacks;                     // Whether there are any brackets.
} LeftSide;

static void initLeftSide(LeftSide *left) {
    left->names = 0;
    left->values = 0;
    left->unpacks = false;
}

// Adds [count] names in brackets, or 0 for one without. False if that is too many.
static bool addToLeftSide(LeftSide *left, int count) {
    int names = count > 0 ? count : 1;
    if (left->names + names > MAX_TARGETS) {
        return false;
    }
    left->names += names;
    left->inBrackets[left->values++] = (uint8_t)count;
    left->unpacks = left->unpacks || count > 0;
    return true;
}

// Compiles the values on the right of [left], up to one on the stack for each
// of its names.
static void assignedValues(Compiler *compiler, const LeftSide *left) {
    Parser *parser = compiler->parser;
    int values = 0;

    do {
        expression(compiler);
        if (values < left->values && left->inBrackets[values] > 0) {
            emitUnpack(compiler, left->inBrackets[values]);
        }
        values++;
    } while (match(parser, TOKEN_COMMA));

    if (values != left->values) {
        syntaxError(parser, "Expect %d value%s but got %d%s", left->values, left->values == 1 ? "" : "s", values,
                    values == 1 ? " ('[a, b] = list' takes a list apart)" : "");
    }
}

// var name;  var name = value;  def name = value;
// var a, b = 1, 2;  var [a, b] = list;
//
// `def` declares constants: they need a value and cannot be assigned to,
// which the compiler checks.
static void declarationStmt(Compiler *compiler, bool isConstant) {
    Parser *parser = compiler->parser;
    uint16_t globals[MAX_TARGETS];
    int count = 0;
    LeftSide left;
    initLeftSide(&left);

    do {
        int before = count;
        bool brackets = match(parser, TOKEN_LEFT_BRACKET);
        do {
            consume(parser, TOKEN_IDENTIFIER, "Expect identifier");
            Token name = parser->previous;
            uint16_t global = declareVariable(compiler, &name);
            reportIfUnused(compiler);
            if (isConstant) {
                fixVariable(compiler, global, &name);
            }
            if (count < MAX_TARGETS) {
                globals[count] = global;
            }
            count++;
        } while (brackets && match(parser, TOKEN_COMMA));
        if (brackets) {
            consume(parser, TOKEN_RIGHT_BRACKET, "Expect right bracket ']' after the names");
        }
        if (!addToLeftSide(&left, brackets ? count - before : 0)) {
            syntaxError(parser, "Too many names in one declaration");
        }
    } while (match(parser, TOKEN_COMMA));

    if (match(parser, TOKEN_EQUAL)) {
        assignedValues(compiler, &left);
    } else if (isConstant) {
        syntaxErrorAtCurrent(parser, "Expect '=' after the name: a constant needs a value");
    } else if (left.unpacks) {
        syntaxErrorAtCurrent(parser, "Expect '=' and the list that the brackets take apart");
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
        for (int i = left.names - 1; i >= 0; i--) {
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
    int braces;
} ParseState;

static void saveParseState(Parser *parser, ParseState *state) {
    state->lexer = *parser->lexer;
    state->current = parser->current;
    state->previous = parser->previous;
    state->braces = parser->braces;
}

// A parse that was given up stays at its end.
static void restoreParseState(Parser *parser, ParseState *state) {
    if (parser->aborted) {
        return;
    }
    *parser->lexer = state->lexer;
    parser->current = state->current;
    parser->previous = state->previous;
    parser->braces = state->braces;
}

// Goes on to the token that ends the target of an assignment the look is
// in: the comma after it, or the `=`. False if there is none. How many
// targets it holds in brackets, `[a, b] =`, goes to [inBrackets].
static bool skimTarget(Skim *ahead, int *inBrackets) {
    *inBrackets = ahead->token.type == TOKEN_LEFT_BRACKET ? 1 : 0;
    bool ended = false;
    for (; noxSkim(ahead); noxSkimOn(ahead)) {
        if (noxSkimAt(ahead, TOKEN_COMMA) || noxSkimAt(ahead, TOKEN_EQUAL)) {
            return true;
        }
        if (ended) {
            *inBrackets = 0;  // More comes after the bracket, `[a, b][0] =`: it built a list.
        } else if (*inBrackets > 0 && ahead->depth == 1 && ahead->token.type == TOKEN_COMMA) {
            (*inBrackets)++;
        }
        ended = ahead->depth == 0;
    }
    return false;
}

// Looks ahead, without consuming anything, for an assignment with several
// targets, `a, b = ...`, or with some in brackets, `[a, b] = ...`. Tells its
// left side, and where the right side starts.
static bool scanMultipleAssignment(Parser *parser, LeftSide *left, ParseState *values) {
    initLeftSide(left);
    Skim ahead = noxSkimFrom(*parser->lexer, parser->current, TOKEN_EOF);
    int inBrackets;
    for (; skimTarget(&ahead, &inBrackets); noxSkimOn(&ahead)) {
        if (!addToLeftSide(left, inBrackets)) {
            syntaxErrorAtCurrent(parser, "Too many targets in one assignment");
            return false;
        }
        if (ahead.token.type == TOKEN_EQUAL) {
            values->previous = ahead.token;
            values->lexer = ahead.lexer;
            values->current = noxLexToken(&values->lexer);
            values->braces = parser->braces;
            return left->values > 1 || left->unpacks;
        }
    }
    return false;
}

// Compiles the assignment to the target that comes up, of the value in [slot].
static void assignTarget(Compiler *compiler, int slot) {
    Parser *parser = compiler->parser;
    int inBrackets;
    Skim ahead = noxSkimFrom(*parser->lexer, parser->current, TOKEN_EOF);
    skimTarget(&ahead, &inBrackets);
    compiler->storeEnd = ahead.token.chars;
    compiler->storeSlot = slot;
    compiler->stored = false;

    // A target inside the target of another multiple assignment keeps
    // within that one's limit too, since it ends before it.
    const char *outerLimit = parser->limit;
    parser->limit = ahead.token.chars;

    parsePrecedence(compiler, PREC_ASSIGNMENT);

    parser->limit = outerLimit;
    compiler->storeEnd = NULL;
    if (!compiler->stored) {
        syntaxError(parser, "Invalid assignment target");
    }
}

// a, b = b, a;  list[0], map.key = 1, 2;  [quotient, rest] = divide(7, 2);
//
// Every value on the right is computed before anything is assigned, then the
// targets are assigned from left to right. The targets come first in the
// source, so the parser goes back to them after the values:
//
//         <value 1> ... <value n>      (one for `[a, b]` goes on with OP_UNPACK 2)
//         <target 1 = value 1>         (the value is read from its slot)
//         ...
//         OP_POP x n
//
// False, with nothing consumed, if another statement comes up. (A function
// of its own: what it holds would make the frame of every statement larger.)
static NOX_NOINLINE bool multipleAssignmentStmt(Compiler *compiler) {
    Parser *parser = compiler->parser;
    int slot = compiler->slotCount;

    LeftSide left;
    ParseState values;
    if (!scanMultipleAssignment(parser, &left, &values)) {
        return false;
    }

    ParseState targets;
    saveParseState(parser, &targets);
    restoreParseState(parser, &values);
    assignedValues(compiler, &left);

    ParseState end;
    saveParseState(parser, &end);

    if (slot + left.names > UINT8_COUNT) {
        syntaxError(parser, "Too many variables are in scope");
    }

    restoreParseState(parser, &targets);
    for (int i = 0; i < left.values && !parser->panic; i++) {
        int inBrackets = left.inBrackets[i];
        if (inBrackets > 0) {
            advance(parser);  // The left bracket.
        }
        for (int j = 0; j < (inBrackets > 0 ? inBrackets : 1) && !parser->panic; j++) {
            assignTarget(compiler, slot++);
            advance(parser);  // The comma after it, the right bracket or the `=`.
        }
        if (inBrackets > 0) {
            advance(parser);  // The comma or the `=` after the bracket.
        }
    }

    // Even after an error: going on from inside a target would compile the
    // values again, and the values of every such statement inside them.
    restoreParseState(parser, &end);
    for (int i = 0; i < left.names; i++) {
        emitOp(compiler, OP_POP);
    }
    consume(parser, TOKEN_SEMICOLON, "Expect semicolon ';' after assignment");
    return true;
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

// `= value` after the parameter in [slot]: the value it has when the call
// leaves it out, worked out anew at each such call:
//
//         OP_GET_LOCAL parameter
//         OP_JUMP_IF_GIVEN given
//         <value>
//         OP_SET_LOCAL parameter
//  given:
static void defaultValue(Compiler *compiler, int slot) {
    compiler->function->defaults++;
    emitOp(compiler, OP_GET_LOCAL);
    emitByte(compiler, (uint8_t)slot);
    int given = emitJump(compiler, OP_JUMP_IF_GIVEN);
    expression(compiler);
    storeValue(compiler, slot);
    patchJump(compiler, given);
}

// The parameters, from `(` to `)`. Their values are on the stack from the
// start, so all have their slots at once, but each gets its name when its turn
// comes: a default value sees those before it. One of the form `[x, y]` is
// taken apart then, into variables above the parameters.
static void parameterList(Compiler *compiler) {
    Parser *parser = compiler->parser;
    ObjFunction *function = compiler->function;
    int count = noxArgumentsAhead(parser->current, *parser->lexer, NULL);
    for (int i = 0; i < count && i < UINT8_MAX; i++) {
        adjustSlots(compiler, 1);
        addHiddenLocal(compiler);
    }

    consume(parser, TOKEN_LEFT_PAREN, "Expect left paren '(' after identifier");
    if (!check(parser, TOKEN_RIGHT_PAREN)) {
        do {
            int slot = ++function->arity;
            if (slot > UINT8_MAX) {
                syntaxErrorAtCurrent(parser, "Too many parameters");
            }

            Names names;
            bool brackets = match(parser, TOKEN_LEFT_BRACKET);
            namesFrom(parser, &names);
            if (brackets) {
                readNamesInBrackets(parser, &names);
            } else {
                readName(parser, &names);
            }

            if (match(parser, TOKEN_EQUAL)) {
                defaultValue(compiler, slot);
            } else if (function->defaults > 0) {
                syntaxError(parser, "A parameter without a default value cannot follow one that has it");
            }

            if (brackets) {
                emitOp(compiler, OP_GET_LOCAL);
                emitByte(compiler, (uint8_t)slot);
                emitUnpack(compiler, names.count);
                declareNames(compiler, &names);
            } else if (!parser->panic) {
                refuseSecond(compiler, &names.first);
                nameLocal(compiler, &compiler->locals[slot], names.first);
                markLocalInitialized(compiler, slot);
            }
        } while (match(parser, TOKEN_COMMA) && !check(parser, TOKEN_RIGHT_PAREN));  // A trailing comma.
    }
    consume(parser, TOKEN_RIGHT_PAREN, "Expect right paren ')' after parameters");
}

// Compiles a function from its parameter list on, leaving the new closure on
// the stack. Returns how many parameters it has.
static NOX_NOINLINE int functionOfKind(Compiler *compiler, ObjString *identifier, bool isInit) {
    Compiler functionCompiler;
    initCompiler(compiler->vm, compiler->parser, &functionCompiler, identifier);
    functionCompiler.isInit = isInit;
    functionCompiler.classId = compiler->parser->methodClass;  // Not that of a function inside it.
    compiler->parser->methodClass = -1;
    int line = functionCompiler.parser->previous.line;

    openScope(&functionCompiler);

    parameterList(&functionCompiler);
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

static void function(Compiler *compiler, ObjString *identifier) {
    functionOfKind(compiler, identifier, false);
}

// An anonymous function expression: `fun (params) { body }`.
static void funLiteral(Compiler *compiler, bool canAssign) {
    if (isClassOperator(compiler->parser->current.type)) {
        syntaxErrorAtCurrent(compiler->parser, "An operator can only be declared in a class");
        advance(compiler->parser);
    }
    function(compiler, noxCopyString(compiler->vm, "anonymous", 9));
}

// Tells a check what is called by [name], just declared as [global]: the
// class [klass], or a function (-1) with [arity] parameters, the last
// [defaults] of which a call may leave out.
static void checkCallable(Compiler *compiler, Token *name, uint16_t global, int klass, int arity, int defaults) {
    noxCheckFunction(compiler->vm, name->chars, name->length, placeOf(compiler->parser, name).offset, compiler->scopeDepth == 0 ? global : -1,
                     compiler->enclosing == NULL && compiler->scopeDepth <= 1, klass, arity, defaults);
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
        int arity = noxArgumentsAhead(parser->current, *parser->lexer, &defaults);
        checkCallable(compiler, &name, global, -1, arity, defaults);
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
static NOX_NOINLINE void fieldInitializer(Compiler *compiler, Token *name) {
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
        bool required = count > 1 || !check(parser, TOKEN_EQUAL);
        if (parser->checkClass >= 0) {
            noxCheckClassMember(compiler->vm, parser->checkClass, name.chars, name.length, required ? NOX_CHECK_REQUIRED : NOX_CHECK_FIELD, 0);
        }
        if (required) {
            emitOp(compiler, OP_CLASS_REQUIRED);
            emitShort(compiler, makeIdentifierConstant(compiler, &name));
        }
    } while (match(parser, TOKEN_COMMA));

    if (match(parser, TOKEN_EQUAL)) {
        if (count > 1) {
            syntaxError(parser, "A field with an initial value needs a 'var' of its own");
        }
        bool constant = isConstantField(parser);
        if (constant) {
            expression(compiler);
        } else {
            emitOp(compiler, OP_NIL);
        }
        emitOp(compiler, OP_CLASS_FIELD);
        emitShort(compiler, makeIdentifierConstant(compiler, &name));
        if (!constant) {
            fieldInitializer(compiler, &name);
        }
    }
    consume(parser, TOKEN_SEMICOLON, "Expect semicolon ';' after field");
}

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

// class Name is Parent { var field = value; fun method(self) { } }
//
// Makes a class and binds it to a variable, like `fun` does a function. The
// class stays on top of the stack while its body adds to it.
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
    parser->checkClass = -1;
    if (compiler->vm->check != NULL) {
        parser->checkClass = noxCheckClass(compiler->vm, name.chars, name.length, placeOf(parser, &name));
        checkCallable(compiler, &name, global, parser->checkClass, 0, 0);
    }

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
    int braces = parser->braces;
    while (!parser->panic && !check(parser, TOKEN_RIGHT_BRACE) && !check(parser, TOKEN_EOF)) {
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
                int arity = noxArgumentsAhead(parser->current, *parser->lexer, &defaults);
                noxCheckClassMember(compiler->vm, parser->checkClass, function.chars, function.length, arity, defaults);
                parser->methodClass = parser->checkClass;
            }
            int arity = functionOfKind(compiler, noxCopyString(compiler->vm, function.chars, function.length), isInit);

            // An operator takes its operands and nothing else.
            if (isOperator && function.type == TOKEN_MINUS && arity == 1) {
                function.chars = NOX_UNARY_MINUS;
                function.length = (int)strlen(NOX_UNARY_MINUS);
            } else if (isOperator && arity != 2) {
                if (function.type == TOKEN_MINUS) {
                    syntaxError(parser, "Operator '-' takes one or two parameters");
                } else {
                    syntaxError(parser, "An operator takes two parameters");
                }
            }
            emitOp(compiler, OP_CLASS_METHOD);
            emitShort(compiler, makeIdentifierConstant(compiler, &function));
        } else {
            syntaxErrorAtCurrent(parser, "Expect 'var', 'fun' or right brace '}' in a class");
            parser->braces--;  // Goes on as if the class had ended here.
            break;
        }
        if (parser->panic) {
            synchronize(parser, braces);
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
static NOX_NOINLINE void deferStmt(Compiler *compiler) {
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
    int braces = parser->braces;
    if (enterNesting(parser, 1)) {
        statementBody(compiler);
    }
    leaveNesting(parser, 1);
    if (parser->panic) {
        synchronize(parser, braces);
        compiler->slotCount = compiler->localCount;  // Whatever it had on the stack.
    }
}

static void statementBody(Compiler *compiler) {
    // Under nox_set_debug every statement starts by saying so; a block
    // leaves it to the statements in it.
    if (!check(compiler->parser, TOKEN_LEFT_BRACE)) {
        emitLine(compiler, compiler->parser->current.line);
    }
    bool bodyStart = compiler->bodyStart;
    compiler->bodyStart = false;

    // A function whose body is one `if`, `match` or `for` with values in its
    // blocks returns the value, as with any other single expression.
    TokenType word = compiler->parser->current.type;
    if (bodyStart && (word == TOKEN_IF || word == TOKEN_MATCH || word == TOKEN_FOR) &&
        noxBranchesHoldValues(*compiler->parser->lexer, compiler->parser->current)) {
        exprStmt(compiler, true);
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
        leaveLoopStmt(compiler, true);
    } else if (match(compiler->parser, TOKEN_CONTINUE)) {
        leaveLoopStmt(compiler, false);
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
    } else if (!multipleAssignmentStmt(compiler)) {
        // (Any expression may start a target: `a`, `f()[0]`, `(x).y`.)
        exprStmt(compiler, bodyStart);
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
    parser.current.type = TOKEN_EOF;  // Nothing is read yet.
    parser.source = source;
    parser.sourceEnd = source + strlen(source);
    parser.hadError = false;
    parser.panic = false;
    parser.nesting = 0;
    parser.braces = 0;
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
