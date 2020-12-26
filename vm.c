#include "vm.h"

#include "memory.h"

#ifdef DEBUG
#include "debug.h"
#endif

static VM vm;
static Lexer lexer;
static Parser parser;
static Compiler *current = NULL;

static ParseRule *getRule(TokenType type);

static void errorAt(Token *token, const char *message) {
    if (parser.panicMode)
        return;

    parser.panicMode = true;

    fprintf(stderr, "line %d: %s", token->line, message);

    if (token->type == TOKEN_EOF) {
        fprintf(stderr, " near end.");
    } else if (token->type == TOKEN_ERROR) {
        // Nothing.
    } else {
        fprintf(stderr, " near '%.*s'.", token->length, token->start);
    }

    fprintf(stderr, "\n");

    parser.hadError = true;
}

static void error(const char *message) {
    errorAt(&parser.previous, message);
}

static void errorAtCurrent(const char *message) {
    errorAt(&parser.current, message);
}

static void advance() {
    parser.previous = parser.current;

    for (;;) {
        parser.current = lexToken(&lexer);
        if (parser.current.type != TOKEN_ERROR)
            break;

        errorAtCurrent(parser.current.start);
    }
}

static void initParser(Parser *parser) {
    parser->hadError = false;
    parser->panicMode = false;
}

static void synchronize() {
    parser.panicMode = false;

    while (parser.current.type != TOKEN_EOF) {
        if (parser.previous.type == TOKEN_SEMICOLON)
            return;

        switch (parser.current.type) {
            case TOKEN_FUN:
            case TOKEN_VAR:
            case TOKEN_IF:
            case TOKEN_WHILE:
            case TOKEN_PRINT:
            case TOKEN_RETURN:
                return;
            default:
                // Do nothing.
                ;
        }

        advance();
    }
}

static bool check(TokenType type) {
    return parser.current.type == type;
}

static void consume(TokenType type, const char *message) {
    if (check(type)) {
        advance();
        return;
    }

    errorAtCurrent(message);
}

static bool match(TokenType type) {
    if (!check(type))
        return false;

    advance();

    return true;
}

static void parsePrecedence(Precedence precedence) {
    advance();
    ParseFn prefixRule = getRule(parser.previous.type)->prefix;
    if (prefixRule == NULL) {
        error("Expect expression");
        return;
    }

    bool canAssign = precedence <= PREC_ASSIGNMENT;
    prefixRule(canAssign);

    while (precedence <= getRule(parser.current.type)->precedence) {
        advance();
        ParseFn infixRule = getRule(parser.previous.type)->infix;
        infixRule(canAssign);
    }

    if (canAssign && match(TOKEN_EQUAL)) {
        error("Cannot perform assignment");
    }
}

static void expression() {
    parsePrecedence(PREC_ASSIGNMENT);
}

static void grouping(bool canAssign) {
    expression();
    consume(TOKEN_RIGHT_PAREN, "Expect ')' after expression");
}

static void statement();
static void declaration();

static void initValueArray(ValueArray *array) {
    array->values = NULL;
    array->capacity = 0;
    array->count = 0;
}

static void writeValueArray(ValueArray *array, Value value) {
    if (array->capacity < array->count + 1) {
        int oldCapacity = array->capacity;
        array->capacity = GROW_CAPACITY(oldCapacity);
        array->values = GROW_ARRAY(Value, array->values, oldCapacity, array->capacity);
    }

    array->values[array->count] = value;
    array->count++;
}

static void freeValueArray(ValueArray *array) {
    FREE_ARRAY(Value, array->values, array->capacity);
    initValueArray(array);
}

static void initChunk(Chunk *chunk) {
    chunk->count = 0;
    chunk->capacity = 0;
    chunk->code = NULL;
    chunk->lines = NULL;
    initValueArray(&chunk->constants);
}

static void writeChunk(Chunk *chunk, uint8_t byte, int line) {
    if (chunk->capacity < chunk->count + 1) {
        int oldCapacity = chunk->capacity;
        chunk->capacity = GROW_CAPACITY(oldCapacity);
        chunk->code = GROW_ARRAY(uint8_t, chunk->code, oldCapacity, chunk->capacity);

        chunk->lines = GROW_ARRAY(int, chunk->lines, oldCapacity, chunk->capacity);
    }

    chunk->code[chunk->count] = byte;
    chunk->lines[chunk->count] = line;
    chunk->count++;
}

static void freeChunk(Chunk *chunk) {
    FREE_ARRAY(uint8_t, chunk->code, chunk->capacity);
    FREE_ARRAY(int, chunk->lines, chunk->capacity);
    freeValueArray(&chunk->constants);
    initChunk(chunk);
}

static int addConstant(Chunk *chunk, Value value) {
    writeValueArray(&chunk->constants, value);
    return chunk->constants.count - 1;
}

static void emitByte(uint8_t byte) {
    writeChunk(&current->function->chunk, byte, parser.previous.line);
}

static void emitBytes(uint8_t byte1, uint8_t byte2) {
    emitByte(byte1);
    emitByte(byte2);
}

static int emitJump(uint8_t instruction) {
    emitByte(instruction);
    emitBytes(0xff, 0xff);
    return current->function->chunk.count - 2;
}

static void patchJump(int offset) {
    // -2 to adjust for the bytecode for the jump offset itself.
    int jump = current->function->chunk.count - offset - 2;

    if (jump > UINT16_MAX) {
        error("Too much code to jump over");
    }
    current->function->chunk.code[offset] = (jump >> 8) & 0xff;
    current->function->chunk.code[offset + 1] = jump & 0xff;
}

static void emitLoop(int loopStart) {
    emitByte(OP_LOOP);

    int offset = current->function->chunk.count - loopStart + 2;

    if (offset > UINT16_MAX)
        error("Too much code to loop back");

    emitBytes((offset >> 8) & 0xff, offset & 0xff);
}

static void emitReturn() {
    emitBytes(OP_NIL, OP_RETURN);
}

static uint8_t makeConstant(Value value) {
    int constant = addConstant(&current->function->chunk, value);
    if (constant > UINT8_MAX) {
        error("Too many constants in one chunk");
        return 0;
    }

    return (uint8_t)constant;
}

static uint8_t makeIdentifierConstant(Token *identifier) {
    return makeConstant(OBJ_VAL(copyString(identifier->start, identifier->length)));
}

static void emitConstant(Value value) {
    emitBytes(OP_CONSTANT, makeConstant(value));
}

static void literal(bool canAssign) {
    switch (parser.previous.type) {
        case TOKEN_STRING:
            // If Nox supported string escape sequences like \", \n, \\, we’d translate those here.
            // Since it doesn’t, we can take the characters as they are (without the quotes of course).
            emitConstant(OBJ_VAL(copyString(parser.previous.start + 1, parser.previous.length - 2)));
            break;
        case TOKEN_NUMBER:
            emitConstant(NUMBER_VAL(strtod(parser.previous.start, NULL)));
            break;
        case TOKEN_TRUE:
            emitByte(OP_TRUE);
            break;
        case TOKEN_FALSE:
            emitByte(OP_FALSE);
            break;
        case TOKEN_NIL:
            emitByte(OP_NIL);
            break;
        default:
            return;  // Unreachable.
    }
}

static void and_(bool canAssign) {
    int endJump = emitJump(OP_AND);

    emitByte(OP_POP);
    parsePrecedence(PREC_AND);

    patchJump(endJump);
}

static void or_(bool canAssign) {
    int endJump = emitJump(OP_OR);

    emitByte(OP_POP);
    parsePrecedence(PREC_OR);

    patchJump(endJump);
}

static void binary(bool canAssign) {
    // Remember the operator.
    TokenType operatorType = parser.previous.type;

    // Compile the right operand.
    ParseRule *rule = getRule(operatorType);
    parsePrecedence((Precedence)(rule->precedence + 1));

    // Emit the operator instruction.
    switch (operatorType) {
        case TOKEN_BANG_EQUAL:
            emitByte(OP_NOT_EQUAL);
            break;
        case TOKEN_EQUAL_EQUAL:
            emitByte(OP_EQUAL);
            break;
        case TOKEN_GREATER:
            emitByte(OP_GREATER);
            break;
        case TOKEN_GREATER_EQUAL:
            emitByte(OP_GREATER_EQUAL);
            break;
        case TOKEN_LESS:
            emitByte(OP_LESS);
            break;
        case TOKEN_LESS_EQUAL:
            emitByte(OP_LESS_EQUAL);
            break;
        case TOKEN_TILDE:
            emitByte(OP_CONCAT);
            break;
        case TOKEN_PLUS:
            emitByte(OP_ADD);
            break;
        case TOKEN_MINUS:
            emitByte(OP_SUBTRACT);
            break;
        case TOKEN_STAR:
            emitByte(OP_MULTIPLY);
            break;
        case TOKEN_SLASH:
            emitByte(OP_DIVIDE);
            break;
        default:
            return;  // Unreachable.
    }
}

static void unary(bool canAssign) {
    TokenType operatorType = parser.previous.type;

    // Compile the operand.
    parsePrecedence(PREC_UNARY);

    // Emit the operator instruction.
    switch (operatorType) {
        case TOKEN_NOT:
        case TOKEN_BANG:
            emitByte(OP_NOT);
            break;
        case TOKEN_MINUS:
            emitByte(OP_NEGATE);
            break;
        default:
            return;  // Unreachable.
    }
}

static void initCompiler(Compiler *compiler) {
    compiler->enclosing = current;

    compiler->function = NULL;
    compiler->localCount = 0;
    compiler->scopeDepth = 0;
    compiler->function = allocateFunction();

    current = compiler;

    // The compiler implicitly claims stack slot zero for the VM’s own internal use.
    Local *local = &compiler->locals[compiler->localCount++];
    local->depth = 0;
    local->isUpvalue = false;
    local->identifier.start = "";
    local->identifier.length = 0;
}

static ObjFunction *closeCompiler() {
    emitReturn();
    ObjFunction *function = current->function;

#ifdef DEBUG_PRINT_CODE
    if (!parser.hadError) {
        disassembleChunk(&function->chunk, function->identifier != NULL ? function->identifier->chars : "main");
    }
#endif

    current = current->enclosing;
    return function;
}

static bool identifiersEqual(Token *a, Token *b) {
    if (a->length != b->length)
        return false;

    return memcmp(a->start, b->start, a->length) == 0;
}

static void addLocal(Compiler *compiler, Token identifier) {
    if (compiler->localCount == UINT8_COUNT) {
        error("Too many variables are in scope");
        return;
    }

    Local *local = &compiler->locals[compiler->localCount++];
    local->identifier = identifier;
    local->depth = -1;
    local->isUpvalue = false;
}

static int addUpvalue(Compiler *compiler, uint8_t index, bool isLocal) {
    int upvalueCount = compiler->function->upvalueCount;

    for (int i = 0; i < upvalueCount; i++) {
        Upvalue *upvalue = &compiler->upvalues[i];
        if (upvalue->index == index && upvalue->isLocal == isLocal) {
            return i;
        }
    }

    if (upvalueCount == UINT8_COUNT) {
        error("Too many variables are in scope");
        return 0;
    }

    compiler->upvalues[upvalueCount].isLocal = isLocal;
    compiler->upvalues[upvalueCount].index = index;

    return compiler->function->upvalueCount++;
}

static int resolveLocal(Compiler *compiler, Token *identifier) {
    for (int i = compiler->localCount - 1; i >= 0; i--) {
        Local *local = &compiler->locals[i];
        if (identifiersEqual(identifier, &local->identifier)) {
            if (local->depth == -1) {
                error("Cannot resolve variable");
            }
            return i;
        }
    }

    return -1;
}

static int resolveUpvalue(Compiler *compiler, Token *identifier) {
    if (compiler->enclosing == NULL)
        return -1;

    int local = resolveLocal(compiler->enclosing, identifier);
    if (local != -1) {
        compiler->enclosing->locals[local].isUpvalue = true;
        return addUpvalue(compiler, (uint8_t)local, true);
    }

    int upvalue = resolveUpvalue(compiler->enclosing, identifier);
    if (upvalue != -1) {
        return addUpvalue(compiler, (uint8_t)upvalue, false);
    }

    return -1;
}

static void declareVariable(Compiler *compiler, Token *identifier) {
    // Global variables are implicitly declared.
    if (compiler->scopeDepth == 0)
        return;

    for (int i = compiler->localCount - 1; i >= 0; i--) {
        Local *local = &compiler->locals[i];
        if (local->depth != -1 && local->depth < compiler->scopeDepth) {
            break;
        }

        if (identifiersEqual(identifier, &local->identifier)) {
            error("Variable already declared in this scope");
        }
    }

    addLocal(compiler, *identifier);
}

static void variable(bool canAssign) {
    uint8_t getOp, setOp;
    int arg = resolveLocal(current, &parser.previous);
    if (arg != -1) {
        getOp = OP_GET_LOCAL;
        setOp = OP_SET_LOCAL;
    } else if ((arg = resolveUpvalue(current, &parser.previous)) != -1) {
        getOp = OP_GET_UPVALUE;
        setOp = OP_SET_UPVALUE;
    } else {
        arg = makeIdentifierConstant(&parser.previous);
        getOp = OP_GET_GLOBAL;
        setOp = OP_SET_GLOBAL;
    }

    if (canAssign && match(TOKEN_EQUAL)) {
        expression();
        emitBytes(setOp, (uint8_t)arg);
    } else {
        emitBytes(getOp, (uint8_t)arg);
    }
}

static uint8_t parseVariable(Compiler *compiler) {
    consume(TOKEN_IDENTIFIER, "Expect an identifier");

    declareVariable(compiler, &parser.previous);
    if (compiler->scopeDepth > 0)
        return 0;

    return makeIdentifierConstant(&parser.previous);
}

static void markInitialized(Compiler *compiler) {
    if (compiler->scopeDepth == 0)
        return;

    compiler->locals[compiler->localCount - 1].depth = compiler->scopeDepth;
}

static void defineVariable(Compiler *compiler, uint8_t global) {
    if (compiler->scopeDepth > 0) {
        markInitialized(compiler);
        return;
    }

    emitBytes(OP_DEFINE_GLOBAL, global);
}

static void openScope(Compiler *compiler) {
    compiler->scopeDepth++;
}

static void closeScope(Compiler *compiler) {
    compiler->scopeDepth--;

    while (compiler->localCount > 0 && compiler->locals[compiler->localCount - 1].depth > compiler->scopeDepth) {
        if (compiler->locals[compiler->localCount - 1].isUpvalue) {
            emitByte(OP_CLOSE_UPVALUE);
        } else {
            emitByte(OP_POP);
        }
        compiler->localCount--;
    }
}

static void block() {
    while (!check(TOKEN_RIGHT_BRACE) && !check(TOKEN_EOF)) {
        declaration();
    }
}

static void function() {
    Compiler compiler;
    initCompiler(&compiler);

    // User-defined functions have names.
    current->function->identifier = copyString(parser.previous.start, parser.previous.length);

    openScope(current);

    // Compile the parameter list.
    consume(TOKEN_LEFT_PAREN, "Expect '(' before parameters");
    if (!check(TOKEN_RIGHT_PAREN)) {
        do {
            current->function->arity++;
            if (current->function->arity > UINT8_MAX) {
                errorAtCurrent("Cannot have more than 255 parameters");
            }

            uint8_t paramConstant = parseVariable(current);
            defineVariable(current, paramConstant);
        } while (match(TOKEN_COMMA));
    }
    consume(TOKEN_RIGHT_PAREN, "Expect ')' after parameters");

    // The body.
    consume(TOKEN_LEFT_BRACE, "Expect '{' before function body");
    block();
    consume(TOKEN_RIGHT_BRACE, "Expect '}' after function body");

    // We close Compiler completely when we reach the end of the function body,
    // so there’s no need to close the lingering outermost scope...
    // closeScope(current);

    ObjFunction *function = closeCompiler();

    emitBytes(OP_CLOSURE, makeConstant(OBJ_VAL(function)));

    for (int i = 0; i < function->upvalueCount; i++) {
        emitByte(compiler.upvalues[i].isLocal ? 1 : 0);
        emitByte(compiler.upvalues[i].index);
    }
}

static void call(bool canAssign) {
    uint8_t argCount = 0;
    if (!check(TOKEN_RIGHT_PAREN)) {
        do {
            expression();
            argCount++;
            if (argCount == UINT8_MAX) {
                error("Cannot have more than 255 arguments");
            }
        } while (match(TOKEN_COMMA));
    }
    consume(TOKEN_RIGHT_PAREN, "Expect ')' after arguments");
    emitBytes(OP_CALL, argCount);
}

static ParseRule rules[39] = {
    {grouping, call, PREC_CALL},      // TOKEN_LEFT_PAREN
    {NULL, NULL, PREC_NONE},          // TOKEN_RIGHT_PAREN
    {NULL, NULL, PREC_NONE},          // TOKEN_LEFT_BRACE
    {NULL, NULL, PREC_NONE},          // TOKEN_RIGHT_BRACE
    {NULL, NULL, PREC_NONE},          // TOKEN_COMMA
    {NULL, NULL, PREC_NONE},          // TOKEN_DOT
    {unary, binary, PREC_TERM},       // TOKEN_MINUS
    {NULL, binary, PREC_TERM},        // TOKEN_PLUS
    {NULL, NULL, PREC_NONE},          // TOKEN_SEMICOLON
    {NULL, NULL, PREC_NONE},          // TOKEN_COLON
    {NULL, binary, PREC_TERM},        // TOKEN_TILDE
    {NULL, binary, PREC_FACTOR},      // TOKEN_SLASH
    {NULL, binary, PREC_FACTOR},      // TOKEN_STAR
    {unary, NULL, PREC_NONE},         // TOKEN_BANG
    {unary, NULL, PREC_NONE},         // TOKEN_NOT
    {NULL, binary, PREC_EQUALITY},    // TOKEN_BANG_EQUAL
    {NULL, NULL, PREC_NONE},          // TOKEN_EQUAL
    {NULL, binary, PREC_EQUALITY},    // TOKEN_EQUAL_EQUAL
    {NULL, binary, PREC_COMPARISON},  // TOKEN_GREATER
    {NULL, binary, PREC_COMPARISON},  // TOKEN_GREATER_EQUAL
    {NULL, binary, PREC_COMPARISON},  // TOKEN_LESS
    {NULL, binary, PREC_COMPARISON},  // TOKEN_LESS_EQUAL
    {variable, NULL, PREC_NONE},      // TOKEN_IDENTIFIER
    {literal, NULL, PREC_NONE},       // TOKEN_STRING
    {literal, NULL, PREC_NONE},       // TOKEN_NUMBER
    {NULL, and_, PREC_AND},           // TOKEN_AND
    {NULL, NULL, PREC_NONE},          // TOKEN_ELSE
    {literal, NULL, PREC_NONE},       // TOKEN_FALSE
    {NULL, NULL, PREC_NONE},          // TOKEN_FUN
    {NULL, NULL, PREC_NONE},          // TOKEN_IF
    {literal, NULL, PREC_NONE},       // TOKEN_NIL
    {NULL, or_, PREC_OR},             // TOKEN_OR
    {NULL, NULL, PREC_NONE},          // TOKEN_PRINT
    {NULL, NULL, PREC_NONE},          // TOKEN_RETURN
    {literal, NULL, PREC_NONE},       // TOKEN_TRUE
    {NULL, NULL, PREC_NONE},          // TOKEN_VAR
    {NULL, NULL, PREC_NONE},          // TOKEN_WHILE
    {NULL, NULL, PREC_NONE},          // TOKEN_ERROR
    {NULL, NULL, PREC_NONE},          // TOKEN_EOF
};

static ParseRule *getRule(TokenType type) {
    return &rules[type];
}

static void expressionStatement() {
    expression();
    consume(TOKEN_SEMICOLON, "Expect ';' after expression");
    emitByte(OP_POP);
}

static void printStatement() {
    expression();
    consume(TOKEN_SEMICOLON, "Expect ';' after expression");
    emitByte(OP_PRINT);
}

static void ifStatement() {
    expression();
    consume(TOKEN_COLON, "Expect ':' after condition expression");

    int thenJump = emitJump(OP_AND);
    emitByte(OP_POP);
    statement();

    int elseJump = emitJump(OP_JUMP);

    patchJump(thenJump);
    emitByte(OP_POP);

    if (match(TOKEN_ELSE))
        statement();

    patchJump(elseJump);
}

static void returnStatement() {
    if (match(TOKEN_SEMICOLON)) {
        emitReturn();
    } else {
        expression();
        consume(TOKEN_SEMICOLON, "Expect ';' after expression");
        emitByte(OP_RETURN);
    }
}

static void whileStatement() {
    int loopStart = current->function->chunk.count;

    expression();
    consume(TOKEN_COLON, "Expect ':' after condition expression");

    int exitJump = emitJump(OP_AND);

    emitByte(OP_POP);
    statement();

    emitLoop(loopStart);

    patchJump(exitJump);
    emitByte(OP_POP);
}

static void blockStatement() {
    openScope(current);
    block();
    consume(TOKEN_RIGHT_BRACE, "Expect '}' after block statement");
    closeScope(current);
}

static void statement() {
    if (match(TOKEN_PRINT)) {
        printStatement();
    } else if (match(TOKEN_IF)) {
        ifStatement();
    } else if (match(TOKEN_RETURN)) {
        returnStatement();
    } else if (match(TOKEN_WHILE)) {
        whileStatement();
    } else if (match(TOKEN_LEFT_BRACE)) {
        blockStatement();
    } else {
        expressionStatement();
    }
}

static void funDeclaration() {
    uint8_t global = parseVariable(current);
    markInitialized(current);
    function();
    defineVariable(current, global);
}

static void varDeclaration() {
    uint8_t global = parseVariable(current);

    if (match(TOKEN_EQUAL)) {
        expression();
    } else {
        emitByte(OP_NIL);
    }
    consume(TOKEN_SEMICOLON, "Expect ';' after expression");

    defineVariable(current, global);
}

static void declaration() {
    if (match(TOKEN_FUN)) {
        funDeclaration();
    } else if (match(TOKEN_VAR)) {
        varDeclaration();
    } else {
        statement();
    }

    if (parser.panicMode)
        synchronize();
}

static ObjFunction *compile(const char *source) {
    initLexer(&lexer, source);

    Compiler compiler;
    initCompiler(&compiler);

    initParser(&parser);

    advance();
    while (!match(TOKEN_EOF)) {
        declaration();
    }

    ObjFunction *function = closeCompiler();

    return parser.hadError ? NULL : function;
}

static void resetStack() {
    vm.stackTop = vm.stack;
    vm.frameCount = 0;
    // Keep track of open upvalues (the ones that still on the stack)
    vm.upvalues = NULL;
}

static void runtimeError(const char *message, ...) {
    va_list args;
    va_start(args, message);
    vfprintf(stderr, message, args);
    va_end(args);
    fputs(".\n", stderr);

    for (int i = vm.frameCount - 1; i >= 0; i--) {
        CallFrame *frame = &vm.frames[i];
        ObjClosure *closure = frame->closure;

        // -1 because the IP is sitting on the next instruction to be executed.
        size_t instruction = frame->ip - closure->function->chunk.code - 1;

        fprintf(stderr, "line %d in ", closure->function->chunk.lines[instruction]);

        if (closure->function->identifier == NULL) {
            fprintf(stderr, "main\n");
        } else {
            fprintf(stderr, "%s()\n", closure->function->identifier->chars);
        }
    }

    resetStack();
}

static Obj *allocateObject(size_t size, ObjType type) {
    Obj *object = (Obj *)reallocate(NULL, 0, size);
    object->type = type;
    object->next = vm.objects;
    vm.objects = object;

#ifdef DEBUG_LOG_MEMORY
    printf("Allocate %ld for %d %p\n", (long int)size, type, (void *)object);
#endif

    return object;
}

static void freeObject(Obj *object) {
#ifdef DEBUG_LOG_MEMORY
    printf("Free %d %p \n", object->type, (void *)object);
#endif

    switch (object->type) {
        case OBJ_STRING: {
            ObjString *string = (ObjString *)object;
            FREE_ARRAY(char, string->chars, string->length + 1);
            FREE(ObjString, object);
            break;
        }
        case OBJ_UPVALUE:
            FREE(ObjUpvalue, object);
            break;
        case OBJ_FUNCTION: {
            ObjFunction *function = (ObjFunction *)object;
            freeChunk(&function->chunk);
            FREE(ObjFunction, object);
            break;
        }
        case OBJ_CLOSURE: {
            ObjClosure *closure = (ObjClosure *)object;
            FREE_ARRAY(ObjUpvalue *, closure->upvalues, closure->upvalueCount);
            FREE(ObjClosure, object);
            break;
        }
    }
}

#define ALLOCATE_OBJ(type, objType) (type *)allocateObject(sizeof(type), objType)

static uint32_t hashString(const char *key, int length) {
    uint32_t hash = 2166136261u;

    for (int i = 0; i < length; i++) {
        hash ^= key[i];
        hash *= 16777619;
    }

    return hash;
}

static ObjString *allocateString(char *chars, int length, uint32_t hash) {
    ObjString *string = ALLOCATE_OBJ(ObjString, OBJ_STRING);
    string->length = length;
    string->chars = chars;
    string->hash = hash;

    tableSet(&vm.strings, string, NIL_VAL);

    return string;
}

ObjString *takeString(char *chars, int length) {
    uint32_t hash = hashString(chars, length);
    ObjString *interned = tableFindString(&vm.strings, chars, length, hash);

    if (interned != NULL) {
        FREE_ARRAY(char, chars, length + 1);
        return interned;
    }

    return allocateString(chars, length, hash);
}

ObjString *copyString(const char *chars, int length) {
    uint32_t hash = hashString(chars, length);
    ObjString *interned = tableFindString(&vm.strings, chars, length, hash);

    if (interned != NULL)
        return interned;

    char *heapChars = ALLOCATE(char, length + 1);
    memcpy(heapChars, chars, length);
    heapChars[length] = '\0';

    return allocateString(heapChars, length, hash);
}

static ObjString *concat(ObjString *a, ObjString *b) {
    int length = a->length + b->length;
    char *chars = ALLOCATE(char, length + 1);
    memcpy(chars, a->chars, a->length);
    memcpy(chars + a->length, b->chars, b->length);
    chars[length] = '\0';

    ObjString *result = takeString(chars, length);
    return result;
}

ObjUpvalue *allocateUpvalue(Value *slot) {
    ObjUpvalue *upvalue = ALLOCATE_OBJ(ObjUpvalue, OBJ_UPVALUE);
    upvalue->location = slot;
    upvalue->closed = NIL_VAL;
    upvalue->next = NULL;
    return upvalue;
}

ObjFunction *allocateFunction() {
    ObjFunction *function = ALLOCATE_OBJ(ObjFunction, OBJ_FUNCTION);

    function->arity = 0;
    function->upvalueCount = 0;
    function->identifier = NULL;
    initChunk(&function->chunk);

    return function;
}

ObjClosure *allocateClosure(ObjFunction *function) {
    ObjUpvalue **upvalues = ALLOCATE(ObjUpvalue *, function->upvalueCount);
    for (int i = 0; i < function->upvalueCount; i++) {
        upvalues[i] = NULL;
    }

    ObjClosure *closure = ALLOCATE_OBJ(ObjClosure, OBJ_CLOSURE);
    closure->function = function;
    closure->upvalues = upvalues;
    closure->upvalueCount = function->upvalueCount;

    return closure;
}

static void printFunction(ObjFunction *function) {
    printf("%s", function->identifier == NULL ? "main" : function->identifier->chars);
}

static void printObject(Value value) {
    switch (OBJ_TYPE(value)) {
        case OBJ_STRING:
            printf("%s", AS_CSTRING(value));
            break;
        case OBJ_UPVALUE:
            printf("upvalue");
            break;
        case OBJ_FUNCTION:
            printFunction(AS_FUNCTION(value));
            break;
        case OBJ_CLOSURE:
            printFunction(AS_CLOSURE(value)->function);
            break;
    }
}

void printValue(Value value) {
    switch (value.type) {
        case VAL_BOOL:
            printf(AS_BOOL(value) ? "true" : "false");
            break;
        case VAL_NIL:
            printf("nil");
            break;
        case VAL_NUMBER:
            printf("%g", AS_NUMBER(value));
            break;
        case VAL_OBJ:
            printObject(value);
            break;
    }
}

bool valuesEqual(Value a, Value b) {
    if (a.type != b.type)
        return false;

    switch (a.type) {
        case VAL_BOOL:
            return AS_BOOL(a) == AS_BOOL(b);
        case VAL_NIL:
            return true;
        case VAL_NUMBER:
            return AS_NUMBER(a) == AS_NUMBER(b);
        case VAL_OBJ:
            return AS_OBJ(a) == AS_OBJ(b);
    }

    return false;
}

bool valueFalsey(Value value) {
    return IS_NIL(value) || (IS_BOOL(value) && !AS_BOOL(value));
}

static bool callClosure(ObjClosure *closure, int argCount) {
    if (argCount != closure->function->arity) {
        runtimeError("Expected %d arguments but got %d", closure->function->arity, argCount);
        return false;
    }

    if (vm.frameCount == FRAMES_MAX) {
        runtimeError("Stack overflow");
        return false;
    }

    CallFrame *frame = &vm.frames[vm.frameCount++];
    frame->closure = closure;
    frame->ip = closure->function->chunk.code;

    frame->slots = vm.stackTop - argCount - 1;
    return true;
}

static bool callValue(Value callee, int argCount) {
    if (IS_OBJ(callee)) {
        switch (OBJ_TYPE(callee)) {
            case OBJ_CLOSURE:
                return callClosure(AS_CLOSURE(callee), argCount);

            default:
                // Non-callable object type.
                break;
        }
    }

    runtimeError("Cannot perform call");
    return false;
}

static ObjUpvalue *captureUpvalue(Value *local) {
    ObjUpvalue *prevUpvalue = NULL;
    ObjUpvalue *upvalue = vm.upvalues;

    while (upvalue != NULL && upvalue->location > local) {
        prevUpvalue = upvalue;
        upvalue = upvalue->next;
    }

    if (upvalue != NULL && upvalue->location == local)
        return upvalue;

    ObjUpvalue *createdUpvalue = allocateUpvalue(local);
    createdUpvalue->next = upvalue;

    if (prevUpvalue == NULL) {
        vm.upvalues = createdUpvalue;
    } else {
        prevUpvalue->next = createdUpvalue;
    }

    return createdUpvalue;
}

static void closeUpvalues(Value *last) {
    while (vm.upvalues != NULL && vm.upvalues->location >= last) {
        ObjUpvalue *upvalue = vm.upvalues;
        upvalue->closed = *upvalue->location;
        upvalue->location = &upvalue->closed;
        vm.upvalues = upvalue->next;
    }
}

void initVM() {
    resetStack();
    vm.objects = NULL;
    initTable(&vm.globals);
    initTable(&vm.strings);
}

void freeVM() {
    freeTable(&vm.globals);
    freeTable(&vm.strings);

    Obj *objects = vm.objects;
    while (objects != NULL) {
        Obj *next = objects->next;
        freeObject(objects);
        objects = next;
    }
}

static EvalResult run(ObjFunction *function) {
    if (function == NULL)
        return EVAL_COMPILE_ERROR;

#define PUSH(value) (*vm.stackTop++ = value)
#define POP() (*(--vm.stackTop))
#define DROP() (vm.stackTop--)
#define PEEK(distance) (*(vm.stackTop - 1 - distance))
#define READ_BYTE() (*frame->ip++)
#define READ_SHORT() (frame->ip += 2, (uint16_t)((frame->ip[-2] << 8) | frame->ip[-1]))
#define READ_CONSTANT() (frame->closure->function->chunk.constants.values[READ_BYTE()])
#define READ_STRING() AS_STRING(READ_CONSTANT())
#define BINARY_OP(valueType, op)                          \
    do {                                                  \
        if (!IS_NUMBER(PEEK(0)) || !IS_NUMBER(PEEK(1))) { \
            runtimeError("Operands must be numbers");     \
            return EVAL_RUNTIME_ERROR;                    \
        }                                                 \
        double b = AS_NUMBER(PEEK(0));                    \
        double a = AS_NUMBER(PEEK(1));                    \
        DROP();                                           \
        DROP();                                           \
        PUSH(valueType(a op b));                          \
    } while (false)

    PUSH(OBJ_VAL(function));
    ObjClosure *closure = allocateClosure(function);
    DROP();
    PUSH(OBJ_VAL(closure));
    callValue(OBJ_VAL(closure), 0);

    CallFrame *frame = &vm.frames[vm.frameCount - 1];

    for (;;) {
#ifdef DEBUG_PRINT_STACK
        for (Value *slot = vm.stack; slot < vm.stackTop; slot++) {
            printf("[ ");
            printValue(*slot);
            printf(" ]");
        }
        printf("\n");
#endif
#ifdef DEBUG_TRACE_EXECUTION
        disassembleInstruction(&frame->closure->function->chunk, (int)(frame->ip - frame->closure->function->chunk.code));
#endif

        uint8_t instruction;
        switch (instruction = READ_BYTE()) {
            case OP_CONSTANT:
                PUSH(READ_CONSTANT());
                break;
            case OP_NIL:
                PUSH(NIL_VAL);
                break;
            case OP_TRUE:
                PUSH(BOOL_VAL(true));
                break;
            case OP_FALSE:
                PUSH(BOOL_VAL(false));
                break;
            case OP_POP:
                DROP();
                break;
            case OP_GET_LOCAL:
                PUSH(frame->slots[READ_BYTE()]);
                break;
            case OP_SET_LOCAL:
                frame->slots[READ_BYTE()] = PEEK(0);
                break;
            case OP_GET_UPVALUE:
                PUSH(*frame->closure->upvalues[READ_BYTE()]->location);
                break;
            case OP_SET_UPVALUE:
                *frame->closure->upvalues[READ_BYTE()]->location = PEEK(0);
                break;
            case OP_CLOSE_UPVALUE: {
                closeUpvalues(vm.stackTop - 1);
                DROP();
                break;
            }
            case OP_GET_GLOBAL: {
                ObjString *identifier = READ_STRING();
                Value value;
                if (!tableGet(&vm.globals, identifier, &value)) {
                    runtimeError("Undefined variable '%s'", identifier->chars);
                    return EVAL_RUNTIME_ERROR;
                }
                PUSH(value);
                break;
            }
            case OP_DEFINE_GLOBAL: {
                ObjString *identifier = READ_STRING();
                tableSet(&vm.globals, identifier, PEEK(0));
                DROP();
                break;
            }
            case OP_SET_GLOBAL: {
                ObjString *identifier = READ_STRING();
                if (tableSet(&vm.globals, identifier, PEEK(0))) {
                    tableDelete(&vm.globals, identifier);
                    runtimeError("Undefined variable '%s'", identifier->chars);
                    return EVAL_RUNTIME_ERROR;
                }
                break;
            }
            case OP_EQUAL: {
                Value b = POP();
                Value a = POP();
                PUSH(BOOL_VAL(valuesEqual(a, b)));
                break;
            }
            case OP_NOT_EQUAL: {
                Value b = POP();
                Value a = POP();
                PUSH(BOOL_VAL(!valuesEqual(a, b)));
                break;
            }
            case OP_GREATER:
                BINARY_OP(BOOL_VAL, >);
                break;
            case OP_GREATER_EQUAL:
                BINARY_OP(BOOL_VAL, >=);
                break;
            case OP_LESS:
                BINARY_OP(BOOL_VAL, <);
                break;
            case OP_LESS_EQUAL:
                BINARY_OP(BOOL_VAL, <=);
                break;
            case OP_ADD:
                BINARY_OP(NUMBER_VAL, +);
                break;
            case OP_SUBTRACT:
                BINARY_OP(NUMBER_VAL, -);
                break;
            case OP_MULTIPLY:
                BINARY_OP(NUMBER_VAL, *);
                break;
            case OP_DIVIDE:
                BINARY_OP(NUMBER_VAL, /);
                break;
            case OP_CONCAT:
                if (!IS_STRING(PEEK(0)) || !IS_STRING(PEEK(1))) {
                    runtimeError("Operands must be strings");
                    return EVAL_RUNTIME_ERROR;
                }
                ObjString *b = AS_STRING(PEEK(0));
                ObjString *a = AS_STRING(PEEK(1));
                ObjString *c = concat(a, b);
                DROP();
                DROP();
                PUSH(OBJ_VAL(c));
                break;
            case OP_NOT:
                vm.stackTop[-1] = BOOL_VAL(valueFalsey(PEEK(0)));
                break;
            case OP_NEGATE: {
                if (IS_NUMBER(PEEK(0))) {
                    vm.stackTop[-1] = NUMBER_VAL(-AS_NUMBER(PEEK(0)));
                } else {
                    runtimeError("Operand must be a number");
                    return EVAL_RUNTIME_ERROR;
                }
                break;
            }
            case OP_PRINT: {
                printValue(POP());
                printf("\n");
                break;
            }
            case OP_JUMP: {
                uint16_t offset = READ_SHORT();
                frame->ip += offset;
                break;
            }
            case OP_AND: {
                uint16_t offset = READ_SHORT();
                if (valueFalsey(PEEK(0)))
                    frame->ip += offset;

                break;
            }
            case OP_OR: {
                uint16_t offset = READ_SHORT();
                if (!valueFalsey(PEEK(0)))
                    frame->ip += offset;

                break;
            }
            case OP_LOOP: {
                uint16_t offset = READ_SHORT();
                frame->ip -= offset;
                break;
            }
            case OP_CALL: {
                int argCount = READ_BYTE();
                if (!callValue(PEEK(argCount), argCount)) {
                    return EVAL_RUNTIME_ERROR;
                }

                frame = &vm.frames[vm.frameCount - 1];
                break;
            }
            case OP_CLOSURE: {
                ObjFunction *function = AS_FUNCTION(READ_CONSTANT());
                PUSH(OBJ_VAL(function));
                ObjClosure *closure = allocateClosure(function);
                DROP();
                PUSH(OBJ_VAL(closure));

                for (int i = 0; i < closure->upvalueCount; i++) {
                    uint8_t isLocal = READ_BYTE();
                    uint8_t index = READ_BYTE();

                    if (isLocal) {
                        closure->upvalues[i] = captureUpvalue(frame->slots + index);
                    } else {
                        closure->upvalues[i] = frame->closure->upvalues[index];
                    }
                }
                break;
            }
            case OP_RETURN: {
                Value result = POP();

                closeUpvalues(frame->slots);

                vm.frameCount--;
                if (vm.frameCount == 0) {
                    DROP();
                    return EVAL_OK;
                }

                vm.stackTop = frame->slots;
                PUSH(result);

                frame = &vm.frames[vm.frameCount - 1];
                break;
            }
        }
    }

#undef READ_STRING
#undef READ_SHORT
#undef READ_CONSTANT
#undef READ_BYTE
#undef BINARY_OP
#undef PEEK
#undef DROP
#undef POP
#undef PUSH
}

EvalResult eval(const char *source) {
    return run(compile(source));
}
