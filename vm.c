#include "vm.h"

#include "memory.h"

#ifdef DEBUG
#include "debug.h"
#endif

static ParseRule *getRule(TokenType type);
static void statement(VM *vm);
static void declaration(VM *vm);

static void syntaxErrorAt(Parser *parser, Token *token, const char *message) {
    if (parser->panicMode)
        return;

    parser->panicMode = true;

    fprintf(stderr, "line %d: %s", token->line, message);

    switch (token->type) {
        case TOKEN_EOF:
            fprintf(stderr, " near end.");
            break;
        case TOKEN_ERROR:
            // Nothing.
            break;
        default:
            fprintf(stderr, " near '%.*s'.", token->length, token->start);
            break;
    }

    fprintf(stderr, "\n");

    parser->hadError = true;
}

static void syntaxErrorAtCurrent(Parser *parser, const char *message) {
    syntaxErrorAt(parser, &parser->current, message);
}

static void syntaxError(Parser *parser, const char *message) {
    syntaxErrorAt(parser, &parser->previous, message);
}

static void advance(Parser *parser) {
    parser->previous = parser->current;

    for (;;) {
        parser->current = lexToken(&parser->lexer);
        if (parser->current.type != TOKEN_ERROR)
            break;

        syntaxErrorAtCurrent(parser, parser->current.start);
    }
}

static void synchronize(Parser *parser) {
    parser->panicMode = false;

    while (parser->current.type != TOKEN_EOF) {
        if (parser->previous.type == TOKEN_SEMICOLON)
            return;

        switch (parser->current.type) {
            case TOKEN_FUN:
            case TOKEN_VAR:
            case TOKEN_IF:
            case TOKEN_WHILE:
            case TOKEN_RETURN:
                return;
            default:
                // Do nothing.
                ;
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
    if (!check(parser, type))
        return false;

    advance(parser);

    return true;
}

static void initByteArray(ByteArray *array) {
    array->count = 0;
    array->capacity = 0;
    array->values = NULL;
}

static void byteArrayAdd(ByteArray *array, uint8_t value) {
    if (array->capacity < array->count + 1) {
        int oldCapacity = array->capacity;
        array->capacity = GROW_CAPACITY(oldCapacity);
        array->values = GROW_ARRAY(uint8_t, array->values, oldCapacity, array->capacity);
    }

    array->values[array->count] = value;
    array->count++;
}

static void freeByteArray(ByteArray *array) {
    FREE_ARRAY(uint8_t, array->values, array->capacity);
    initByteArray(array);
}

static void initIntArray(IntArray *array) {
    array->count = 0;
    array->capacity = 0;
    array->values = NULL;
}

static void intArrayAdd(IntArray *array, int value) {
    if (array->capacity < array->count + 1) {
        int oldCapacity = array->capacity;
        array->capacity = GROW_CAPACITY(oldCapacity);
        array->values = GROW_ARRAY(int, array->values, oldCapacity, array->capacity);
    }

    array->values[array->count] = value;
    array->count++;
}

static void freeIntArray(IntArray *array) {
    FREE_ARRAY(uint8_t, array->values, array->capacity);
    initIntArray(array);
}

static void initValueArray(ValueArray *array) {
    array->count = 0;
    array->capacity = 0;
    array->values = NULL;
}

static void valueArrayAdd(ValueArray *array, Value value) {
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
    initByteArray(&chunk->bytes);
    initIntArray(&chunk->lines);
    initValueArray(&chunk->constants);
}

static void chunkAdd(Chunk *chunk, uint8_t byte, int line) {
    byteArrayAdd(&chunk->bytes, byte);
    intArrayAdd(&chunk->lines, line);
}

static int chunkAddConstant(Chunk *chunk, Value value) {
    valueArrayAdd(&chunk->constants, value);
    return chunk->constants.count - 1;
}

static void freeChunk(Chunk *chunk) {
    freeByteArray(&chunk->bytes);
    freeIntArray(&chunk->lines);
    freeValueArray(&chunk->constants);
    //initChunk(chunk);
}

static Obj *allocateObject(VM *vm, size_t size, ObjType type) {
    Obj *object = (Obj *)reallocate(NULL, 0, size);
    object->type = type;
    object->next = vm->objects;
    vm->objects = object;

#ifdef DEBUG_LOG_MEMORY
    printf("Allocate %ld %p %d.\n", (long int)size, (void *)object, object->type);
#endif

    return object;
}

#define ALLOCATE_OBJ(vm, type, objType) (type *)allocateObject(vm, sizeof(type), objType)

static ObjString *allocateString(VM *vm, char *chars, int length, uint32_t hash) {
    ObjString *string = ALLOCATE_OBJ(vm, ObjString, OBJ_STRING);
    string->length = length;
    string->chars = chars;
    string->hash = hash;

    tableSet(&vm->strings, string, NIL_VAL);

    return string;
}

static ObjString *takeString(VM *vm, char *chars, int length) {
    uint32_t hash = tableHashString(chars, length);
    ObjString *interned = tableFindString(&vm->strings, chars, length, hash);

    if (interned != NULL) {
        FREE_ARRAY(char, chars, length + 1);
        return interned;
    }

    return allocateString(vm, chars, length, hash);
}

static ObjString *copyString(VM *vm, const char *chars, int length) {
    uint32_t hash = tableHashString(chars, length);
    ObjString *interned = tableFindString(&vm->strings, chars, length, hash);

    if (interned != NULL)
        return interned;

    char *heapChars = ALLOCATE_ARRAY(char, length + 1);
    memcpy(heapChars, chars, length);
    heapChars[length] = '\0';

    return allocateString(vm, heapChars, length, hash);
}

static ObjString *concatString(VM *vm, ObjString *a, ObjString *b) {
    int length = a->length + b->length;
    char *chars = ALLOCATE_ARRAY(char, length + 1);
    memcpy(chars, a->chars, a->length);
    memcpy(chars + a->length, b->chars, b->length);
    chars[length] = '\0';

    ObjString *result = takeString(vm, chars, length);
    return result;
}

static ObjNative *allocateNative(VM *vm, NativeFn function, ObjString *identifier, int arity) {
    ObjNative *native = ALLOCATE_OBJ(vm, ObjNative, OBJ_NATIVE);

    native->identifier = identifier;
    native->arity = arity;
    native->function = function;

    return native;
}

static ObjFunction *allocateFunction(VM *vm, ObjString *identifier) {
    ObjFunction *function = ALLOCATE_OBJ(vm, ObjFunction, OBJ_FUNCTION);

    function->arity = 0;
    function->upvalueCount = 0;
    function->identifier = identifier;
    initChunk(&function->chunk);

    return function;
}

static ObjUpvalue *allocateUpvalue(VM *vm, Value *slot) {
    ObjUpvalue *upvalue = ALLOCATE_OBJ(vm, ObjUpvalue, OBJ_UPVALUE);
    upvalue->location = slot;
    upvalue->closed = NIL_VAL;
    upvalue->next = NULL;
    return upvalue;
}

static ObjClosure *allocateClosure(VM *vm, ObjFunction *function) {
    ObjUpvalue **upvalues = ALLOCATE_ARRAY(ObjUpvalue *, function->upvalueCount);
    for (int i = 0; i < function->upvalueCount; i++) {
        upvalues[i] = NULL;
    }

    ObjClosure *closure = ALLOCATE_OBJ(vm, ObjClosure, OBJ_CLOSURE);
    closure->function = function;
    closure->upvalues = upvalues;
    closure->upvalueCount = function->upvalueCount;

    return closure;
}

static void freeObject(Obj *object) {
#ifdef DEBUG_LOG_MEMORY
    printf("Free %p %d.\n", (void *)object, object->type);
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
        case OBJ_NATIVE:
            FREE(ObjNative, object);
            break;
    }
}

static void parsePrecedence(VM *vm, Precedence precedence) {
    advance(&vm->parser);
    ParseFn prefixRule = getRule(vm->parser.previous.type)->prefix;
    if (prefixRule == NULL) {
        syntaxError(&vm->parser, "Expect expression");
        return;
    }

    bool canAssign = precedence <= PREC_ASSIGNMENT;
    prefixRule(vm, canAssign);

    while (precedence <= getRule(vm->parser.current.type)->precedence) {
        advance(&vm->parser);
        ParseFn infixRule = getRule(vm->parser.previous.type)->infix;
        infixRule(vm, canAssign);
    }

    if (canAssign && match(&vm->parser, TOKEN_EQUAL)) {
        syntaxError(&vm->parser, "Cannot resolve assignment");
    }
}

static void expression(VM *vm) {
    parsePrecedence(vm, PREC_ASSIGNMENT);
}

static void grouping(VM *vm, bool canAssign) {
    expression(vm);
    consume(&vm->parser, TOKEN_RIGHT_PAREN, "Expect ')' after expression");
}

static void emitByte(VM *vm, uint8_t byte) {
    chunkAdd(&vm->compiler->function->chunk, byte, vm->parser.previous.line);
}

static int emitJump(VM *vm, uint8_t instruction) {
    emitByte(vm, instruction);
    emitByte(vm, 0xff);
    emitByte(vm, 0xff);
    return vm->compiler->function->chunk.bytes.count - 2;
}

static void patchJump(VM *vm, int offset) {
    // -2 to adjust for the bytecode for the jump offset itself.
    int jump = vm->compiler->function->chunk.bytes.count - offset - 2;

    if (jump > UINT16_MAX) {
        syntaxError(&vm->parser, "Too much code to jump over");
    }
    vm->compiler->function->chunk.bytes.values[offset] = (jump >> 8) & 0xff;
    vm->compiler->function->chunk.bytes.values[offset + 1] = jump & 0xff;
}

static void emitLoop(VM *vm, int loopStart) {
    emitByte(vm, OP_LOOP);

    int offset = vm->compiler->function->chunk.bytes.count - loopStart + 2;

    if (offset > UINT16_MAX)
        syntaxError(&vm->parser, "Too much code to loop back");

    emitByte(vm, (offset >> 8) & 0xff);
    emitByte(vm, offset & 0xff);
}

static void emitReturn(VM *vm) {
    emitByte(vm, OP_NIL);
    emitByte(vm, OP_RETURN);
}

static uint8_t makeConstant(VM *vm, Value value) {
    int constant = chunkAddConstant(&vm->compiler->function->chunk, value);
    if (constant > UINT8_MAX) {
        syntaxError(&vm->parser, "Too many constants in chunk");
        return 0;
    }

    return (uint8_t)constant;
}

static uint8_t makeIdentifierConstant(VM *vm, Token *identifier) {
    return makeConstant(vm, OBJ_VAL(copyString(vm, identifier->start, identifier->length)));
}

static void emitConstant(VM *vm, Value value) {
    emitByte(vm, OP_CONSTANT);
    emitByte(vm, makeConstant(vm, value));
}

static void literal(VM *vm, bool canAssign) {
    switch (vm->parser.previous.type) {
        case TOKEN_STRING:
            // If Nox supported string escape sequences like \\, \n, \", \r, \t", we’d translate those here.
            // Since it doesn’t, we can take the characters as they are (without the quotes of course).
            emitConstant(vm, OBJ_VAL(copyString(vm, vm->parser.previous.start + 1, vm->parser.previous.length - 2)));
            break;
        case TOKEN_NUMBER:
            emitConstant(vm, NUMBER_VAL(strtod(vm->parser.previous.start, NULL)));
            break;
        case TOKEN_TRUE:
            emitByte(vm, OP_TRUE);
            break;
        case TOKEN_FALSE:
            emitByte(vm, OP_FALSE);
            break;
        case TOKEN_NIL:
            emitByte(vm, OP_NIL);
            break;
        default:
            return;  // Unreachable.
    }
}

static void and_(VM *vm, bool canAssign) {
    int endJump = emitJump(vm, OP_AND);

    emitByte(vm, OP_POP);
    parsePrecedence(vm, PREC_AND);

    patchJump(vm, endJump);
}

static void or_(VM *vm, bool canAssign) {
    int endJump = emitJump(vm, OP_OR);

    emitByte(vm, OP_POP);
    parsePrecedence(vm, PREC_OR);

    patchJump(vm, endJump);
}

static void binary(VM *vm, bool canAssign) {
    // Remember the operator.
    TokenType operatorType = vm->parser.previous.type;

    // Compile the right operand.
    ParseRule *rule = getRule(operatorType);
    parsePrecedence(vm, (Precedence)(rule->precedence + 1));

    // Emit the operator instruction.
    switch (operatorType) {
        case TOKEN_BANG_EQUAL:
            emitByte(vm, OP_NOT_EQUAL);
            break;
        case TOKEN_EQUAL_EQUAL:
            emitByte(vm, OP_EQUAL);
            break;
        case TOKEN_GREATER:
            emitByte(vm, OP_GREATER);
            break;
        case TOKEN_GREATER_EQUAL:
            emitByte(vm, OP_GREATER_EQUAL);
            break;
        case TOKEN_LESS:
            emitByte(vm, OP_LESS);
            break;
        case TOKEN_LESS_EQUAL:
            emitByte(vm, OP_LESS_EQUAL);
            break;
        case TOKEN_TILDE:
            emitByte(vm, OP_CONCAT);
            break;
        case TOKEN_PLUS:
            emitByte(vm, OP_ADD);
            break;
        case TOKEN_MINUS:
            emitByte(vm, OP_SUBTRACT);
            break;
        case TOKEN_STAR:
            emitByte(vm, OP_MULTIPLY);
            break;
        case TOKEN_SLASH:
            emitByte(vm, OP_DIVIDE);
            break;
        default:
            return;  // Unreachable.
    }
}

static void unary(VM *vm, bool canAssign) {
    // Remember the operator.
    TokenType operatorType = vm->parser.previous.type;

    // Compile the operand.
    parsePrecedence(vm, PREC_UNARY);

    // Emit the operator instruction.
    switch (operatorType) {
        case TOKEN_NOT:
        case TOKEN_BANG:
            emitByte(vm, OP_NOT);
            break;
        case TOKEN_MINUS:
            emitByte(vm, OP_NEGATE);
            break;
        default:
            return;  // Unreachable.
    }
}

static void initCompiler(VM *vm, Compiler *compiler, ObjString *identifier) {
    compiler->enclosing = vm->compiler;

    compiler->function = NULL;
    compiler->localCount = 0;
    compiler->scopeDepth = 0;
    compiler->function = allocateFunction(vm, identifier);

    vm->compiler = compiler;

    Local *local = &compiler->locals[compiler->localCount++];
    local->depth = 0;
    local->isUpvalue = false;
    local->identifier.start = "";
    local->identifier.length = 0;
}

static ObjFunction *closeCompiler(VM *vm) {
    emitReturn(vm);
    ObjFunction *function = vm->compiler->function;

#ifdef DEBUG_PRINT_CODE
    if (!vm->parser.hadError) {
        disassembleChunk(&function->chunk, function->identifier->chars);
    }
#endif

    vm->compiler = vm->compiler->enclosing;
    return function;
}

static bool identifiersEqual(Token *a, Token *b) {
    if (a->length != b->length)
        return false;

    return memcmp(a->start, b->start, a->length) == 0;
}

static void addLocal(VM *vm, Compiler *compiler, Token identifier) {
    if (compiler->localCount == UINT8_COUNT) {
        syntaxError(&vm->parser, "Too many variables are in scope");
        return;
    }

    Local *local = &compiler->locals[compiler->localCount++];
    local->depth = -1;
    local->isUpvalue = false;
    local->identifier = identifier;
}

static int addUpvalue(VM *vm, Compiler *compiler, uint8_t index, bool isLocal) {
    int upvalueCount = compiler->function->upvalueCount;

    for (int i = 0; i < upvalueCount; i++) {
        Upvalue *upvalue = &compiler->upvalues[i];
        if (upvalue->index == index && upvalue->isLocal == isLocal) {
            return i;
        }
    }

    if (upvalueCount == UINT8_COUNT) {
        syntaxError(&vm->parser, "Too many variables are in scope");
        return 0;
    }

    compiler->upvalues[upvalueCount].isLocal = isLocal;
    compiler->upvalues[upvalueCount].index = index;

    return compiler->function->upvalueCount++;
}

static int resolveLocal(VM *vm, Compiler *compiler, Token *identifier) {
    for (int i = compiler->localCount - 1; i >= 0; i--) {
        Local *local = &compiler->locals[i];
        if (identifiersEqual(identifier, &local->identifier)) {
            if (local->depth == -1) {
                syntaxError(&vm->parser, "Cannot resolve variable");
            }
            return i;
        }
    }

    return -1;
}

static int resolveUpvalue(VM *vm, Compiler *compiler, Token *identifier) {
    if (compiler->enclosing == NULL)
        return -1;

    int local = resolveLocal(vm, compiler->enclosing, identifier);
    if (local != -1) {
        compiler->enclosing->locals[local].isUpvalue = true;
        return addUpvalue(vm, compiler, (uint8_t)local, true);
    }

    int upvalue = resolveUpvalue(vm, compiler->enclosing, identifier);
    if (upvalue != -1) {
        return addUpvalue(vm, compiler, (uint8_t)upvalue, false);
    }

    return -1;
}

static void variable(VM *vm, bool canAssign) {
    uint8_t getOp, setOp;
    int arg = resolveLocal(vm, vm->compiler, &vm->parser.previous);
    if (arg != -1) {
        getOp = OP_GET_LOCAL;
        setOp = OP_SET_LOCAL;
    } else if ((arg = resolveUpvalue(vm, vm->compiler, &vm->parser.previous)) != -1) {
        getOp = OP_GET_UPVALUE;
        setOp = OP_SET_UPVALUE;
    } else {
        arg = makeIdentifierConstant(vm, &vm->parser.previous);
        getOp = OP_GET_GLOBAL;
        setOp = OP_SET_GLOBAL;
    }

    if (canAssign && match(&vm->parser, TOKEN_EQUAL)) {
        expression(vm);
        emitByte(vm, setOp);
    } else {
        emitByte(vm, getOp);
    }

    emitByte(vm, (uint8_t)arg);
}

static uint8_t declareVariable(VM *vm, Compiler *compiler, Token *identifier) {
    // Global variables are implicitly declared.
    if (compiler->scopeDepth == 0)
        return makeIdentifierConstant(vm, &vm->parser.previous);

    for (int i = compiler->localCount - 1; i >= 0; i--) {
        Local *local = &compiler->locals[i];
        if (local->depth != -1 && local->depth < compiler->scopeDepth) {
            break;
        }

        if (identifiersEqual(identifier, &local->identifier)) {
            syntaxError(&vm->parser, "Variable is already in scope");
        }
    }

    addLocal(vm, compiler, *identifier);

    return 0;
}

static void initializeVariable(Compiler *compiler) {
    if (compiler->scopeDepth == 0)
        return;

    compiler->locals[compiler->localCount - 1].depth = compiler->scopeDepth;
}

static void defineVariable(VM *vm, Compiler *compiler, uint8_t global) {
    if (compiler->scopeDepth > 0) {
        initializeVariable(compiler);
        return;
    }

    emitByte(vm, OP_DEFINE_GLOBAL);
    emitByte(vm, global);
}

static void openScope(Compiler *compiler) {
    compiler->scopeDepth++;
}

static void closeScope(VM *vm, Compiler *compiler) {
    compiler->scopeDepth--;

    while (compiler->localCount > 0 && compiler->locals[compiler->localCount - 1].depth > compiler->scopeDepth) {
        if (compiler->locals[compiler->localCount - 1].isUpvalue) {
            emitByte(vm, OP_CLOSE_UPVALUE);
        } else {
            emitByte(vm, OP_POP);
        }
        compiler->localCount--;
    }
}

static void call(VM *vm, bool canAssign) {
    int argCount = 0;
    if (!check(&vm->parser, TOKEN_RIGHT_PAREN)) {
        do {
            expression(vm);
            argCount++;
            if (argCount == UINT8_MAX) {
                syntaxError(&vm->parser, "Too many arguments");
            }
        } while (match(&vm->parser, TOKEN_COMMA));
    }
    consume(&vm->parser, TOKEN_RIGHT_PAREN, "Expect ')' after arguments");
    emitByte(vm, OP_CALL);
    emitByte(vm, argCount);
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

static void expressionStatement(VM *vm) {
    expression(vm);
    consume(&vm->parser, TOKEN_SEMICOLON, "Expect ';' after expression");
    emitByte(vm, OP_POP);
}

static void block(VM *vm) {
    while (!check(&vm->parser, TOKEN_RIGHT_BRACE) && !check(&vm->parser, TOKEN_EOF)) {
        declaration(vm);
    }
}

static void ifStatement(VM *vm) {
    expression(vm);
    consume(&vm->parser, TOKEN_SEMICOLON, "Expect ';' after expression");

    int thenJump = emitJump(vm, OP_AND);
    emitByte(vm, OP_POP);
    statement(vm);

    int elseJump = emitJump(vm, OP_JUMP);

    patchJump(vm, thenJump);
    emitByte(vm, OP_POP);

    if (match(&vm->parser, TOKEN_ELSE))
        statement(vm);

    patchJump(vm, elseJump);
}

static void returnStatement(VM *vm) {
    if (match(&vm->parser, TOKEN_SEMICOLON)) {
        emitReturn(vm);
    } else {
        expression(vm);
        consume(&vm->parser, TOKEN_SEMICOLON, "Expect ';' after expression");
        emitByte(vm, OP_RETURN);
    }
}

static void whileStatement(VM *vm) {
    int loopStart = vm->compiler->function->chunk.bytes.count;

    expression(vm);
    consume(&vm->parser, TOKEN_SEMICOLON, "Expect ';' after expression");

    int exitJump = emitJump(vm, OP_AND);
    emitByte(vm, OP_POP);
    statement(vm);

    emitLoop(vm, loopStart);

    patchJump(vm, exitJump);
    emitByte(vm, OP_POP);
}

static void blockStatement(VM *vm) {
    openScope(vm->compiler);
    block(vm);
    consume(&vm->parser, TOKEN_RIGHT_BRACE, "Expect '}' after unterminated block");
    closeScope(vm, vm->compiler);
}

static void statement(VM *vm) {
    if (match(&vm->parser, TOKEN_IF)) {
        ifStatement(vm);
    } else if (match(&vm->parser, TOKEN_RETURN)) {
        returnStatement(vm);
    } else if (match(&vm->parser, TOKEN_WHILE)) {
        whileStatement(vm);
    } else if (match(&vm->parser, TOKEN_LEFT_BRACE)) {
        blockStatement(vm);
    } else {
        expressionStatement(vm);
    }
}

static void funDeclaration(VM *vm) {
    consume(&vm->parser, TOKEN_IDENTIFIER, "Expect an identifier");
    uint8_t global = declareVariable(vm, vm->compiler, &vm->parser.previous);
    initializeVariable(vm->compiler);

    Compiler compiler;
    initCompiler(vm, &compiler, copyString(vm, vm->parser.previous.start, vm->parser.previous.length));

    openScope(vm->compiler);

    // Compile the parameter list.
    consume(&vm->parser, TOKEN_LEFT_PAREN, "Expect '(' before parameters");
    if (!check(&vm->parser, TOKEN_RIGHT_PAREN)) {
        do {
            vm->compiler->function->arity++;
            if (vm->compiler->function->arity > UINT8_MAX) {
                syntaxErrorAtCurrent(&vm->parser, "Too many parameters");
            }

            consume(&vm->parser, TOKEN_IDENTIFIER, "Expect an identifier");
            uint8_t paramConstant = declareVariable(vm, vm->compiler, &vm->parser.previous);
            defineVariable(vm, vm->compiler, paramConstant);
        } while (match(&vm->parser, TOKEN_COMMA));
    }
    consume(&vm->parser, TOKEN_RIGHT_PAREN, "Expect ')' after parameters");

    // The body.
    consume(&vm->parser, TOKEN_LEFT_BRACE, "Expect '{' before body");
    block(vm);
    consume(&vm->parser, TOKEN_RIGHT_BRACE, "Expect '}' after body");

    //closeScope(vm, vm->compiler);

    ObjFunction *function = closeCompiler(vm);

    emitByte(vm, OP_CLOSURE);
    emitByte(vm, makeConstant(vm, OBJ_VAL(function)));

    for (int i = 0; i < function->upvalueCount; i++) {
        emitByte(vm, compiler.upvalues[i].isLocal ? 1 : 0);
        emitByte(vm, compiler.upvalues[i].index);
    }

    defineVariable(vm, vm->compiler, global);
}

static void varDeclaration(VM *vm) {
    consume(&vm->parser, TOKEN_IDENTIFIER, "Expect an identifier");
    uint8_t global = declareVariable(vm, vm->compiler, &vm->parser.previous);

    if (match(&vm->parser, TOKEN_EQUAL)) {
        expression(vm);
    } else {
        emitByte(vm, OP_NIL);
    }
    consume(&vm->parser, TOKEN_SEMICOLON, "Expect ';' after expression");

    defineVariable(vm, vm->compiler, global);
}

static void declaration(VM *vm) {
    if (match(&vm->parser, TOKEN_FUN)) {
        funDeclaration(vm);
    } else if (match(&vm->parser, TOKEN_VAR)) {
        varDeclaration(vm);
    } else {
        statement(vm);
    }

    if (vm->parser.panicMode)
        synchronize(&vm->parser);
}

static void resetStack(VM *vm) {
    vm->stackTop = vm->stack;
    vm->frameCount = 0;
    // Keep track of open upvalues (the ones that still on the stack)
    vm->upvalues = NULL;
}

static void runtimeError(VM *vm, const char *message, ...) {
    va_list args;
    va_start(args, message);
    vfprintf(stderr, message, args);
    va_end(args);
    fputs(".\n", stderr);

    for (int i = vm->frameCount - 1; i >= 0; i--) {
        CallFrame *frame = &vm->frames[i];
        ObjClosure *closure = frame->closure;

        // -1 because the IP is sitting on the next instruction to be executed.
        size_t instruction = frame->ip - closure->function->chunk.bytes.values - 1;

        fprintf(stderr, "line %d in '%s'\n", closure->function->chunk.lines.values[instruction], closure->function->identifier->chars);
    }

    resetStack(vm);
}

static void printObject(Value value) {
    switch (OBJ_TYPE(value)) {
        case OBJ_STRING:
            printf("%s", AS_CSTRING(value));
            break;
        case OBJ_NATIVE:
            printf("%s", AS_NATIVE(value)->identifier->chars);
            break;
        case OBJ_FUNCTION:
            printf("%s", AS_FUNCTION(value)->identifier->chars);
            break;
        case OBJ_UPVALUE:
            printf("upvalue");
            break;
        case OBJ_CLOSURE:
            printf("%s", AS_CLOSURE(value)->function->identifier->chars);
            break;
    }
}

void printValue(Value value) {
    switch (value.type) {
        case VAL_NUMBER:
            printf("%g", AS_NUMBER(value));
            break;
        case VAL_BOOL:
            printf(AS_BOOL(value) ? "true" : "false");
            break;
        case VAL_NIL:
            printf("nil");
            break;
        case VAL_OBJ:
            printObject(value);
            break;
    }
}

static bool valuesEqual(Value a, Value b) {
    if (a.type != b.type)
        return false;

    switch (a.type) {
        case VAL_NUMBER:
            return AS_NUMBER(a) == AS_NUMBER(b);
        case VAL_BOOL:
            return AS_BOOL(a) == AS_BOOL(b);
        case VAL_NIL:
            return true;
        case VAL_OBJ:
            return AS_OBJ(a) == AS_OBJ(b);
    }

    return false;
}

static bool valueFalsey(Value value) {
    return IS_NIL(value) || (IS_BOOL(value) && !AS_BOOL(value));
}

static bool callNative(VM *vm, ObjNative *callee, int argCount) {
    if (argCount != callee->arity) {
        runtimeError(vm, "Expected %d arguments but got %d", callee->arity, argCount);
        return false;
    }

    NativeFn native = callee->function;
    Value result = native(argCount, vm->stackTop - argCount);

    vm->stackTop -= argCount + 1;

    *vm->stackTop++ = result;  // TODO: PUSH
    return true;
}

static bool callClosure(VM *vm, ObjClosure *callee, int argCount) {
    if (argCount != callee->function->arity) {
        runtimeError(vm, "Expected %d arguments but got %d", callee->function->arity, argCount);
        return false;
    }

    if (vm->frameCount == FRAMES_MAX) {
        runtimeError(vm, "Too many callframes");
        return false;
    }
    CallFrame *frame = &vm->frames[vm->frameCount++];
    frame->closure = callee;
    frame->ip = callee->function->chunk.bytes.values;

    frame->slots = vm->stackTop - argCount - 1;
    return true;
}

static bool callValue(VM *vm, Value callee, int argCount) {
    if (IS_OBJ(callee)) {
        switch (OBJ_TYPE(callee)) {
            case OBJ_NATIVE:
                return callNative(vm, AS_NATIVE(callee), argCount);
            case OBJ_CLOSURE:
                return callClosure(vm, AS_CLOSURE(callee), argCount);

            default:
                // Non callable object type.
                ;
        }
    }

    runtimeError(vm, "Cannot resolve call");
    return false;
}

static ObjUpvalue *captureUpvalue(VM *vm, Value *local) {
    ObjUpvalue *prevUpvalue = NULL;
    ObjUpvalue *upvalue = vm->upvalues;

    while (upvalue != NULL && upvalue->location > local) {
        prevUpvalue = upvalue;
        upvalue = upvalue->next;
    }

    if (upvalue != NULL && upvalue->location == local)
        return upvalue;

    ObjUpvalue *createdUpvalue = allocateUpvalue(vm, local);
    createdUpvalue->next = upvalue;

    if (prevUpvalue == NULL) {
        vm->upvalues = createdUpvalue;
    } else {
        prevUpvalue->next = createdUpvalue;
    }

    return createdUpvalue;
}

static void closeUpvalues(VM *vm, Value *last) {
    while (vm->upvalues != NULL && vm->upvalues->location >= last) {
        ObjUpvalue *upvalue = vm->upvalues;
        upvalue->closed = *upvalue->location;
        upvalue->location = &upvalue->closed;
        vm->upvalues = upvalue->next;
    }
}

static void defineNative(VM *vm, const char *identifier, NativeFn native, int arity) {
    *vm->stackTop++ = OBJ_VAL(copyString(vm, identifier, (int)strlen(identifier)));         // TODO: PUSH
    *vm->stackTop++ = OBJ_VAL(allocateNative(vm, native, AS_STRING(vm->stack[0]), arity));  // TODO: PUSH
    tableSet(&vm->globals, AS_STRING(vm->stack[0]), vm->stack[1]);
    vm->stackTop--;  // TODO: DROP
    vm->stackTop--;  // TODO: DROP
}

static Value printNative(int argCount, Value *args) {
    printValue(args[0]);
    printf("\n");
    return NIL_VAL;
}

void initVM(VM *vm) {
    resetStack(vm);
    vm->objects = NULL;
    initTable(&vm->globals);
    initTable(&vm->strings);

    defineNative(vm, "print", printNative, 1);
}

void freeVM(VM *vm) {
    freeTable(&vm->globals);
    freeTable(&vm->strings);

    Obj *objects = vm->objects;
    while (objects != NULL) {
        Obj *next = objects->next;
        freeObject(objects);
        objects = next;
    }
}

static ObjFunction *compile(VM *vm, const char *source) {
    Lexer lexer;
    initLexer(&lexer, source);

    Parser parser;
    parser.lexer = lexer;
    parser.hadError = false;
    parser.panicMode = false;

    vm->parser = parser;

    vm->compiler = NULL;
    Compiler compiler;
    initCompiler(vm, &compiler, copyString(vm, "main", 4));

    advance(&vm->parser);
    while (!match(&vm->parser, TOKEN_EOF)) {
        declaration(vm);
    }

    ObjFunction *function = closeCompiler(vm);

    return vm->parser.hadError ? NULL : function;
}

static EvalResult run(VM *vm, ObjFunction *function) {
    if (function == NULL)
        return EVAL_SYNTAX_ERROR;

#define PUSH(value) (*vm->stackTop++ = value)
#define POP() (*(--vm->stackTop))
#define DROP() (vm->stackTop--)
#define PEEK1() (*(vm->stackTop - 1))
#define PEEK2() (*(vm->stackTop - 2))
#define PEEKN(n) (*(vm->stackTop - 1 - n))

    PUSH(OBJ_VAL(function));
    ObjClosure *closure = allocateClosure(vm, function);
    DROP();
    PUSH(OBJ_VAL(closure));
    callValue(vm, OBJ_VAL(closure), 0);

    CallFrame *frame = &vm->frames[vm->frameCount - 1];

#define READ_BYTE() (*frame->ip++)
#define READ_SHORT() (frame->ip += 2, (uint16_t)((frame->ip[-2] << 8) | frame->ip[-1]))
#define READ_CONSTANT() (frame->closure->function->chunk.constants.values[READ_BYTE()])
#define READ_STRING() AS_STRING(READ_CONSTANT())
#define BINARY_OP(valueType, op)                          \
    do {                                                  \
        if (!IS_NUMBER(PEEK1()) || !IS_NUMBER(PEEK2())) { \
            runtimeError(vm, "Operands must be numbers"); \
            return EVAL_RUNTIME_ERROR;                    \
        }                                                 \
        double b = AS_NUMBER(POP());                      \
        double a = AS_NUMBER(POP());                      \
        PUSH(valueType(a op b));                          \
    } while (false)

    for (;;) {
#ifdef DEBUG_PRINT_STACK
        for (Value *slot = vm->stack; slot < vm->stackTop; slot++) {
            printf("[ ");
            printValue(*slot);
            printf(" ]");
        }
        printf("\n");
#endif

#ifdef DEBUG_TRACE_EXECUTION
        disassembleInstruction(&frame->closure->function->chunk, (int)(frame->ip - frame->closure->function->chunk.bytes.values));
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
                frame->slots[READ_BYTE()] = PEEK1();
                break;
            case OP_GET_UPVALUE:
                PUSH(*frame->closure->upvalues[READ_BYTE()]->location);
                break;
            case OP_SET_UPVALUE:
                *frame->closure->upvalues[READ_BYTE()]->location = PEEK1();
                break;
            case OP_CLOSE_UPVALUE: {
                closeUpvalues(vm, vm->stackTop - 1);
                DROP();
                break;
            }
            case OP_GET_GLOBAL: {
                ObjString *identifier = READ_STRING();
                Value value;
                if (!tableGet(&vm->globals, identifier, &value)) {
                    runtimeError(vm, "Undefined variable '%s'", identifier->chars);
                    return EVAL_RUNTIME_ERROR;
                }
                PUSH(value);
                break;
            }
            case OP_DEFINE_GLOBAL: {
                ObjString *identifier = READ_STRING();
                tableSet(&vm->globals, identifier, PEEK1());
                DROP();
                break;
            }
            case OP_SET_GLOBAL: {
                ObjString *identifier = READ_STRING();
                if (tableSet(&vm->globals, identifier, PEEK1())) {
                    tableDel(&vm->globals, identifier);
                    runtimeError(vm, "Undefined variable '%s'", identifier->chars);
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
            case OP_NOT:
                vm->stackTop[-1] = BOOL_VAL(valueFalsey(PEEK1()));
                break;
            case OP_NEGATE: {
                if (!IS_NUMBER(PEEK1())) {
                    runtimeError(vm, "Operand must be a number");
                    return EVAL_RUNTIME_ERROR;
                }
                vm->stackTop[-1] = NUMBER_VAL(-AS_NUMBER(PEEK1()));
                break;
            }
            case OP_CONCAT: {
                if (!IS_STRING(PEEK1()) || !IS_STRING(PEEK2())) {
                    runtimeError(vm, "Operands must be strings");
                    return EVAL_RUNTIME_ERROR;
                }
                ObjString *b = AS_STRING(PEEK1());
                ObjString *a = AS_STRING(PEEK2());
                ObjString *c = concatString(vm, a, b);
                DROP();
                DROP();
                PUSH(OBJ_VAL(c));
                break;
            }
            case OP_JUMP: {
                uint16_t offset = READ_SHORT();
                frame->ip += offset;
                break;
            }
            case OP_AND: {
                uint16_t offset = READ_SHORT();
                if (valueFalsey(PEEK1()))
                    frame->ip += offset;

                break;
            }
            case OP_OR: {
                uint16_t offset = READ_SHORT();
                if (!valueFalsey(PEEK1()))
                    frame->ip += offset;

                break;
            }
            case OP_LOOP: {
                uint16_t offset = READ_SHORT();
                frame->ip -= offset;
                break;
            }
            case OP_CALL: {
                uint8_t argCount = READ_BYTE();
                if (!callValue(vm, PEEKN(argCount), argCount)) {
                    return EVAL_RUNTIME_ERROR;
                }

                frame = &vm->frames[vm->frameCount - 1];
                break;
            }
            case OP_CLOSURE: {
                ObjFunction *function = AS_FUNCTION(READ_CONSTANT());
                PUSH(OBJ_VAL(function));
                ObjClosure *closure = allocateClosure(vm, function);
                DROP();
                PUSH(OBJ_VAL(closure));

                for (int i = 0; i < closure->upvalueCount; i++) {
                    uint8_t isLocal = READ_BYTE();
                    uint8_t index = READ_BYTE();

                    if (isLocal) {
                        closure->upvalues[i] = captureUpvalue(vm, frame->slots + index);
                    } else {
                        closure->upvalues[i] = frame->closure->upvalues[index];
                    }
                }
                break;
            }
            case OP_RETURN: {
                Value result = POP();

                closeUpvalues(vm, frame->slots);

                vm->frameCount--;
                if (vm->frameCount == 0) {
                    DROP();
                    return EVAL_OK;
                }

                vm->stackTop = frame->slots;
                PUSH(result);

                frame = &vm->frames[vm->frameCount - 1];
                break;
            }
        }
    }

#undef BINARY_OP
#undef READ_STRING
#undef READ_CONSTANT
#undef READ_SHORT
#undef READ_BYTE
#undef PEEKN
#undef PEEK2
#undef PEEK1
#undef DROP
#undef POP
#undef PUSH
}

EvalResult eval(VM *vm, const char *source) {
    return run(vm, compile(vm, source));
}
