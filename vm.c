#include "vm.h"

#ifdef DEBUG
    #include "debug.h"
#endif

/* Memory Management */

void *reallocate(void *pointer, size_t oldSize, size_t newSize) {
    if (newSize == 0) {
        free(pointer);
        return NULL;
    }

    return realloc(pointer, newSize);
}

/* Static Declarations */

static ParseRule *getRule(TokenType type);
static void statement(Compiler *compiler);

/* Data Structures -> Hash Table */

static void initTable(Table *table) {
    table->count = 0;
    table->capacity = 0;
    table->fields = NULL;
}

static Field *tableFindField(Field *fields, int capacity, ObjString *key) {
    uint32_t index = key->hash & (capacity - 1);
    Field *tombstone = NULL;

    for (;;) {
        Field *field = &fields[index];

        if (field->key == NULL) {
            if (IS_NIL(field->value)) {
                // Empty field.
                return tombstone != NULL ? tombstone : field;
            } else {
                // We found a tombstone.
                if (tombstone == NULL)
                    tombstone = field;
            }
        } else if (field->key == key) {
            // We found the key.
            return field;
        }

        index = (index + 1) & (capacity - 1);
    }
}

static void tableAdjustCapacity(Table *table, int capacity) {
    Field *fields = ALLOCATE_ARRAY(Field, capacity);
    for (int i = 0; i < capacity; i++) {
        fields[i].key = NULL;
        fields[i].value = NIL_VAL;
    }

    table->count = 0;
    for (int i = 0; i < table->capacity; i++) {
        Field *field = &table->fields[i];
        if (field->key == NULL)
            continue;

        Field *dest = tableFindField(fields, capacity, field->key);
        dest->key = field->key;
        dest->value = field->value;
        table->count++;
    }

    FREE_ARRAY(Field, table->fields, table->capacity);
    table->fields = fields;
    table->capacity = capacity;
}

static bool tableGet(Table *table, ObjString *key, Value *value) {
    if (table->count == 0)
        return false;

    // Find the field.
    Field *field = tableFindField(table->fields, table->capacity, key);
    if (field->key == NULL)
        return false;

    *value = field->value;
    return true;
}

static bool tableSet(Table *table, ObjString *key, Value value) {
    if (table->count + 1 > table->capacity * TABLE_MAX_LOAD) {
        int capacity = GROW_CAPACITY(table->capacity);
        tableAdjustCapacity(table, capacity);
    }

    Field *field = tableFindField(table->fields, table->capacity, key);

    bool isNewKey = field->key == NULL;
    if (isNewKey && IS_NIL(field->value))
        table->count++;

    field->key = key;
    field->value = value;
    return isNewKey;
}

static bool tableDel(Table *table, ObjString *key) {
    if (table->count == 0)
        return false;

    // Find the field.
    Field *field = tableFindField(table->fields, table->capacity, key);
    if (field->key == NULL)
        return false;

    // Place a tombstone in the field.
    field->key = NULL;
    field->value = BOOL_VAL(true);

    return true;
}

static ObjString *tableFindString(Table *table, const char *key, int length, uint32_t hash) {
    if (table->count == 0)
        return NULL;

    uint32_t index = hash & (table->capacity - 1);

    for (;;) {
        Field *field = &table->fields[index];

        if (field->key == NULL) {
            // Stop if we find an empty non-tombstone field.
            if (IS_NIL(field->value))
                return NULL;
        } else if (field->key->length == length && field->key->hash == hash && memcmp(field->key->chars, key, length) == 0) {
            // We found it.
            return field->key;
        }

        index = (index + 1) & (table->capacity - 1);
    }
}

static void freeTable(Table *table) {
    FREE_ARRAY(Field, table->fields, table->capacity);
    initTable(table);
}

/* Data Structures -> Dynamic Arrays */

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

static void initByteArray(ByteArray *array) {
    array->values = NULL;
    array->capacity = 0;
    array->count = 0;
}

static void writeByteArray(ByteArray *array, uint8_t value) {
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
    array->values = NULL;
    array->capacity = 0;
    array->count = 0;
}

static void writeIntArray(IntArray *array, int value) {
    if (array->capacity < array->count + 1) {
        int oldCapacity = array->capacity;
        array->capacity = GROW_CAPACITY(oldCapacity);

        array->values = GROW_ARRAY(int, array->values, oldCapacity, array->capacity);
    }

    array->values[array->count] = value;
    array->count++;
}

static void freeIntArray(IntArray *array) {
    FREE_ARRAY(int, array->values, array->capacity);
    initIntArray(array);
}

/* Data Structures -> Bytecode Chunk */

static void initChunk(Chunk *chunk) {
    initByteArray(&chunk->code);
    initIntArray(&chunk->lines);
    initValueArray(&chunk->constants);
}

static void writeChunk(Chunk *chunk, uint8_t byte, int line) {
    writeByteArray(&chunk->code, byte);
    writeIntArray(&chunk->lines, line);
}

static int writeChunkConstant(Chunk *chunk, Value value) {
    writeValueArray(&chunk->constants, value);
    return chunk->constants.count - 1;
}

static void freeChunk(Chunk *chunk) {
    freeByteArray(&chunk->code);
    freeIntArray(&chunk->lines);
    freeValueArray(&chunk->constants);
}

/* Parser */

static void syntaxErrorAt(Parser *parser, Token *token, const char *message, ...) {
    if (parser->panic) {
        return;
    }

    parser->panic = true;

    fprintf(stderr, "line %d: ", token->line);

    va_list args;
    va_start(args, message);
    vfprintf(stderr, message, args);
    va_end(args);

    switch (token->type) {
        case TOKEN_EOF: {
            fprintf(stderr, " near end.");
            break;
        }
        case TOKEN_ERROR: {
            // Do nothing.
            break;
        }
        default: {
            fprintf(stderr, " near '%.*s'.", token->length, token->chars);
            break;
        }
    }

    fprintf(stderr, "\n");

    parser->hadError = true;
}

static void syntaxErrorAtCurrent(Parser *parser, const char *message, ...) {
    va_list args;
    va_start(args, message);
    syntaxErrorAt(parser, &parser->current, message, args);
    va_end(args);
}

static void syntaxError(Parser *parser, const char *message, ...) {
    va_list args;
    va_start(args, message);
    syntaxErrorAt(parser, &parser->previous, message, args);
    va_end(args);
}

static void advance(Parser *parser) {
    parser->previous = parser->current;

    for (;;) {
        parser->current = lexToken(parser->lexer);
        if (parser->current.type != TOKEN_ERROR) {
            break;
        }

        syntaxErrorAtCurrent(parser, parser->current.chars);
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
            case TOKEN_VAR:
            case TOKEN_IF:
            case TOKEN_FOR:
            case TOKEN_RETURN: {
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

/* Runtime Objects */

static Obj *allocateObject(VM *vm, size_t size, ObjType type) {
    Obj *object = (Obj *)reallocate(NULL, 0, size);
    object->type = type;
    object->size = size;
    object->next = vm->objects;
    vm->objects = object;

#ifdef DEBUG_TRACE_MEMORY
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

static uint32_t hashString(const char *key, int length) {
    uint32_t hash = 2166136261u;

    for (int i = 0; i < length; i++) {
        hash ^= key[i];
        hash *= 16777619;
    }

    return hash;
}

ObjString *takeString(VM *vm, char *chars, int length) {
    uint32_t hash = hashString(chars, length);
    ObjString *interned = tableFindString(&vm->strings, chars, length, hash);

    if (interned != NULL) {
        FREE_ARRAY(char, chars, length + 1);
        return interned;
    }

    return allocateString(vm, chars, length, hash);
}

ObjString *copyString(VM *vm, const char *chars, int length) {
    uint32_t hash = hashString(chars, length);
    ObjString *interned = tableFindString(&vm->strings, chars, length, hash);

    if (interned != NULL) {
        return interned;
    }

    char *heapChars = ALLOCATE_ARRAY(char, length + 1);
    memcpy(heapChars, chars, length);
    heapChars[length] = '\0';

    return allocateString(vm, heapChars, length, hash);
}

static ObjString *stringifyObject(VM *vm, Value value) {
    switch (OBJ_TYPE(value)) {
        case OBJ_STRING: {
            return AS_STRING(value);
        }
        case OBJ_NATIVE: {
            return AS_NATIVE(value)->identifier;
        }
        case OBJ_FUNCTION: {
            return AS_FUNCTION(value)->identifier;
        }
        case OBJ_UPVALUE: {
            return copyString(vm, "upvalue", 7);
        }
        case OBJ_CLOSURE: {
            return AS_CLOSURE(value)->function->identifier;
        }
        default: {
            return copyString(vm, "unknown", 7);
        }
    }
}

ObjString *stringifyValue(VM *vm, Value value) {
    switch (value.type) {
        case VAL_NUMBER: {
            char buffer[24];
            int length = sprintf(buffer, "%.14g", AS_NUMBER(value));
            return copyString(vm, buffer, length);
        }
        case VAL_BOOL: {
            if (AS_BOOL(value)) {
                return copyString(vm, "true", 4);
            } else {
                return copyString(vm, "false", 5);
            }
        }
        case VAL_NIL: {
            return copyString(vm, "nil", 3);
        }
        case VAL_OBJ: {
            return stringifyObject(vm, value);
        }
        default: {
            return copyString(vm, "unknown", 7);
        }
    }
}

static ObjNative *allocateNative(VM *vm, NativeFn function, ObjString *identifier) {
    ObjNative *native = ALLOCATE_OBJ(vm, ObjNative, OBJ_NATIVE);

    native->identifier = identifier;
    native->function = function;

    return native;
}

static ObjFunction *allocateFunction(VM *vm, ObjString *identifier) {
    ObjFunction *function = ALLOCATE_OBJ(vm, ObjFunction, OBJ_FUNCTION);

    function->identifier = identifier;
    initChunk(&function->chunk);
    function->arity = 0;
    function->upvalueCount = 0;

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
#ifdef DEBUG_TRACE_MEMORY
    printf("Free     %ld %p %d.\n", (long int)object->size, (void *)object, object->type);
#endif

    switch (object->type) {
        case OBJ_STRING: {
            ObjString *string = (ObjString *)object;
            FREE_ARRAY(char, string->chars, string->length + 1);
            FREE(ObjString, object);
            break;
        }
        case OBJ_NATIVE: {
            FREE(ObjNative, object);
            break;
        }
        case OBJ_FUNCTION: {
            ObjFunction *function = (ObjFunction *)object;
            freeChunk(&function->chunk);
            FREE(ObjFunction, object);
            break;
        }
        case OBJ_UPVALUE: {
            FREE(ObjUpvalue, object);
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

/* Compiler */

static void emitByteAtLine(Compiler *compiler, uint8_t byte, int line) {
    writeChunk(&compiler->function->chunk, byte, line);
}

static void emitByte(Compiler *compiler, uint8_t byte) {
    emitByteAtLine(compiler, byte, compiler->parser->previous.line);
}

static uint8_t makeConstant(Compiler *compiler, Value value) {
    int constant = writeChunkConstant(&compiler->function->chunk, value);

    if (constant > UINT8_MAX) {
        syntaxError(compiler->parser, "Too many constants in chunk");
        return 0;
    }

    return (uint8_t)constant;
}

static uint8_t makeIdentifierConstant(Compiler *compiler, Token *identifier) {
    return makeConstant(compiler, OBJ_VAL(copyString(compiler->vm, identifier->chars, identifier->length)));
}

static void emitConstant(Compiler *compiler, Value value) {
    emitByte(compiler, OP_CONSTANT);
    emitByte(compiler, makeConstant(compiler, value));
}

static int emitJump(Compiler *compiler, uint8_t instruction) {
    emitByte(compiler, instruction);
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
}

static void emitLoop(Compiler *compiler, int loopStart) {
    emitByte(compiler, OP_LOOP);

    int offset = compiler->function->chunk.code.count - loopStart + 2;

    if (offset > UINT16_MAX) {
        syntaxError(compiler->parser, "Too much code to loop back");
    }

    emitByte(compiler, (offset >> 8) & 0xff);
    emitByte(compiler, offset & 0xff);
}

static void emitReturn(Compiler *compiler) {
    emitByte(compiler, OP_NIL);
    emitByte(compiler, OP_RETURN);
}

static void initCompiler(VM *vm, Parser *parser, Compiler *compiler, ObjString *identifier) {
    compiler->parser = parser;
    compiler->vm = vm;
    compiler->enclosing = compiler->vm->compiler;
    compiler->function = NULL;
    compiler->localCount = 0;
    compiler->scopeDepth = 0;
    compiler->function = allocateFunction(vm, identifier);
    compiler->vm->compiler = compiler;

    Local *local = &compiler->locals[compiler->localCount++];
    local->depth = 0;
    local->isUpvalue = false;
    local->identifier.chars = "";
    local->identifier.length = 0;
}

static ObjFunction *closeCompiler(Compiler *compiler) {
    emitReturn(compiler);
    ObjFunction *function = compiler->function;

#ifdef DEBUG_PRINT_CODE
    if (!compiler->parser->hadError) {
        disassembleChunk(compiler->vm, &function->chunk, function->identifier->chars);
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

    while (compiler->localCount > 0 && compiler->locals[compiler->localCount - 1].depth > compiler->scopeDepth) {
        if (compiler->locals[compiler->localCount - 1].isUpvalue) {
            emitByte(compiler, OP_CLOSE_UPVALUE);
        } else {
            emitByte(compiler, OP_POP);
        }
        compiler->localCount--;
    }
}

/* Compiler -> Expressions */

static void parsePrecedence(Compiler *compiler, Precedence precedence) {
    advance(compiler->parser);
    ParseFn prefixRule = getRule(compiler->parser->previous.type)->prefix;
    if (prefixRule == NULL) {
        syntaxError(compiler->parser, "Expect expression");
        return;
    }

    bool canAssign = precedence <= PREC_ASSIGNMENT;
    prefixRule(compiler, canAssign);

    while (precedence <= getRule(compiler->parser->current.type)->precedence) {
        advance(compiler->parser);
        ParseFn infixRule = getRule(compiler->parser->previous.type)->infix;
        infixRule(compiler, canAssign);
    }

    if (canAssign && match(compiler->parser, TOKEN_EQUAL)) {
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
    local->identifier = identifier;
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
        syntaxError(compiler->parser, "Too many variables are in scope");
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
                syntaxError(compiler->parser, "Cannot resolve variable");
            }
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
        return addUpvalue(compiler, (uint8_t)local, true);
    }

    int upvalue = resolveUpvalue(compiler->enclosing, identifier);
    if (upvalue != -1) {
        return addUpvalue(compiler, (uint8_t)upvalue, false);
    }

    return -1;
}

static void variableLiteral(Compiler *compiler, bool canAssign) {
    uint8_t getOp, setOp;
    int arg = resolveLocal(compiler, &compiler->parser->previous);
    if (arg != -1) {
        getOp = OP_GET_LOCAL;
        setOp = OP_SET_LOCAL;
    } else if ((arg = resolveUpvalue(compiler, &compiler->parser->previous)) != -1) {
        getOp = OP_GET_UPVALUE;
        setOp = OP_SET_UPVALUE;
    } else {
        arg = makeIdentifierConstant(compiler, &compiler->parser->previous);
        getOp = OP_GET_GLOBAL;
        setOp = OP_SET_GLOBAL;
    }

    if (canAssign && match(compiler->parser, TOKEN_EQUAL)) {
        expression(compiler);
        emitByte(compiler, setOp);
    } else {
        emitByte(compiler, getOp);
    }

    emitByte(compiler, (uint8_t)arg);
}

static void numberLiteral(Compiler *compiler, bool canAssign) {
    Number number = strtod(compiler->parser->previous.chars, NULL);
    emitConstant(compiler, NUMBER_VAL(number));
}

static void stringLiteral(Compiler *compiler, bool canAssign) {
    ByteArray buffer;
    initByteArray(&buffer);

    for (int i = 1;; i++) {
        char c = compiler->parser->previous.chars[i];

        if (c == '"') {
            break;
        }

        if (c == '\0') {
            break;
        }

        if (c == '\\') {
            switch (compiler->parser->previous.chars[++i]) {
                case '"':
                    writeByteArray(&buffer, '"');
                    break;
                case '\\':
                    writeByteArray(&buffer, '\\');
                    break;
                case 'n':
                    writeByteArray(&buffer, '\n');
                    break;
                case 't':
                    writeByteArray(&buffer, '\t');
                    break;
                case '0':
                    writeByteArray(&buffer, '\0');
                    break;
                default:
                    syntaxError(compiler->parser, "Unexpected escape character");
                    break;
            }
        } else {
            writeByteArray(&buffer, c);
        }
    }

    ObjString *string = copyString(compiler->vm, (char *)buffer.values, buffer.count);
    freeByteArray(&buffer);

    emitConstant(compiler, OBJ_VAL(string));
}

/*
static void stringLiteral(Compiler *compiler, bool canAssign) {
    ObjString *string = copyString(compiler->vm, compiler->parser->previous.chars + 1, compiler->parser->previous.length - 2);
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
            emitByte(compiler, OP_TRUE);
            break;
        }
        case TOKEN_FALSE: {
            emitByte(compiler, OP_FALSE);
            break;
        }
        case TOKEN_STRING: {
            stringLiteral(compiler, canAssign);
            break;
        }
        case TOKEN_NIL: {
            emitByte(compiler, OP_NIL);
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
        } while (match(compiler->parser, TOKEN_COMMA));
    }
    consume(compiler->parser, TOKEN_RIGHT_PAREN, "Expect right paren ')' after arguments");
    emitByte(compiler, OP_CALL);
    emitByte(compiler, argCount);
}

static void unary(Compiler *compiler, bool canAssign) {
    // Remember the operator.
    TokenType operatorType = compiler->parser->previous.type;
    // Remember the line the operator is at.
    int operatorLine = compiler->parser->previous.line;

    // Compile the operand.
    parsePrecedence(compiler, PREC_UNARY);

    // Emit the operator instruction.
    switch (operatorType) {
        case TOKEN_NOT:
        case TOKEN_BANG: {
            emitByteAtLine(compiler, OP_NOT, operatorLine);
            break;
        }
        case TOKEN_MINUS: {
            emitByteAtLine(compiler, OP_NEGATE, operatorLine);
            break;
        }
        case TOKEN_HASHTAG: {
            emitByteAtLine(compiler, OP_LENGTH, operatorLine);
            break;
        }
        default: {
            return;  // Unreachable.
        }
    }
}

static void binary(Compiler *compiler, bool canAssign) {
    // Remember the operator.
    TokenType operatorType = compiler->parser->previous.type;
    // Remember the line the operator is at.
    int operatorLine = compiler->parser->previous.line;

    // Compile the right operand.
    ParseRule *rule = getRule(operatorType);
    parsePrecedence(compiler, (Precedence)(rule->precedence + 1));

    // Emit the operator instruction.
    switch (operatorType) {
        case TOKEN_BANG_EQUAL: {
            emitByteAtLine(compiler, OP_NOT_EQUAL, operatorLine);
            break;
        }
        case TOKEN_EQUAL_EQUAL: {
            emitByteAtLine(compiler, OP_EQUAL, operatorLine);
            break;
        }
        case TOKEN_GREATER: {
            emitByteAtLine(compiler, OP_GREATER, operatorLine);
            break;
        }
        case TOKEN_GREATER_EQUAL: {
            emitByteAtLine(compiler, OP_GREATER_EQUAL, operatorLine);
            break;
        }
        case TOKEN_LESS: {
            emitByteAtLine(compiler, OP_LESS, operatorLine);
            break;
        }
        case TOKEN_LESS_EQUAL: {
            emitByteAtLine(compiler, OP_LESS_EQUAL, operatorLine);
            break;
        }
        case TOKEN_DOT_DOT: {
            emitByteAtLine(compiler, OP_CONCAT, operatorLine);
            break;
        }
        case TOKEN_PLUS: {
            emitByteAtLine(compiler, OP_ADD, operatorLine);
            break;
        }
        case TOKEN_MINUS: {
            emitByteAtLine(compiler, OP_SUBTRACT, operatorLine);
            break;
        }
        case TOKEN_STAR: {
            emitByteAtLine(compiler, OP_MULTIPLY, operatorLine);
            break;
        }
        case TOKEN_SLASH: {
            emitByteAtLine(compiler, OP_DIVIDE, operatorLine);
            break;
        }
        default: {
            return;  // Unreachable.
        }
    }
}

static void logicalAnd(Compiler *compiler, bool canAssign) {
    int endJump = emitJump(compiler, OP_AND);

    emitByte(compiler, OP_POP);
    parsePrecedence(compiler, PREC_AND);

    patchJump(compiler, endJump);
}

static void logicalOr(Compiler *compiler, bool canAssign) {
    int endJump = emitJump(compiler, OP_OR);

    emitByte(compiler, OP_POP);
    parsePrecedence(compiler, PREC_OR);

    patchJump(compiler, endJump);
}

static ParseRule rules[] = {
    {group, call, PREC_CALL},         // TOKEN_LEFT_PAREN
    {NULL, NULL, PREC_NONE},          // TOKEN_RIGHT_PAREN
    {NULL, NULL, PREC_NONE},          // TOKEN_LEFT_BRACE
    {NULL, NULL, PREC_NONE},          // TOKEN_RIGHT_BRACE
    {NULL, NULL, PREC_NONE},          // TOKEN_LEFT_BRACKET
    {NULL, NULL, PREC_NONE},          // TOKEN_RIGHT_BRACKET
    {NULL, NULL, PREC_NONE},          // TOKEN_COMMA
    {NULL, NULL, PREC_NONE},          // TOKEN_DOT
    {NULL, binary, PREC_TERM},        // TOKEN_DOT_DOT
    {unary, NULL, PREC_TERM},         // TOKEN_HASHTAG
    {unary, binary, PREC_TERM},       // TOKEN_MINUS
    {NULL, binary, PREC_TERM},        // TOKEN_PLUS
    {NULL, NULL, PREC_NONE},          // TOKEN_SEMICOLON
    {NULL, NULL, PREC_NONE},          // TOKEN_COLON
    {NULL, NULL, PREC_NONE},          // TOKEN_TILDE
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
    {NULL, NULL, PREC_NONE},          // TOKEN_AMP
    {NULL, logicalAnd, PREC_AND},     // TOKEN_AMP_AMP
    {NULL, NULL, PREC_NONE},          // TOKEN_PIPE
    {NULL, logicalOr, PREC_OR},       // TOKEN_PIPE_PIPE
    {literal, NULL, PREC_NONE},       // TOKEN_IDENTIFIER
    {literal, NULL, PREC_NONE},       // TOKEN_STRING
    {literal, NULL, PREC_NONE},       // TOKEN_NUMBER
    {NULL, logicalAnd, PREC_AND},     // TOKEN_AND
    {NULL, NULL, PREC_NONE},          // TOKEN_ELSE
    {literal, NULL, PREC_NONE},       // TOKEN_FALSE
    {NULL, NULL, PREC_NONE},          // TOKEN_FOR
    {NULL, NULL, PREC_NONE},          // TOKEN_FUN
    {NULL, NULL, PREC_NONE},          // TOKEN_IF
    {literal, NULL, PREC_NONE},       // TOKEN_NIL
    {NULL, logicalOr, PREC_OR},       // TOKEN_OR
    {NULL, NULL, PREC_NONE},          // TOKEN_RETURN
    {literal, NULL, PREC_NONE},       // TOKEN_TRUE
    {NULL, NULL, PREC_NONE},          // TOKEN_VAR
    {NULL, NULL, PREC_NONE},          // TOKEN_ERROR
    {NULL, NULL, PREC_NONE},          // TOKEN_EOF
};

static ParseRule *getRule(TokenType type) {
    return &rules[type];
}

/* Compiler -> Statements */

static void exprStmt(Compiler *compiler) {
    expression(compiler);
    consume(compiler->parser, TOKEN_SEMICOLON, "Expect semicolon ';' after expression");
    emitByte(compiler, OP_POP);
}

static void block(Compiler *compiler) {
    while (!check(compiler->parser, TOKEN_RIGHT_BRACE) && !check(compiler->parser, TOKEN_EOF)) {
        statement(compiler);
    }
}

static void blockStmt(Compiler *compiler) {
    openScope(compiler);
    block(compiler);
    consume(compiler->parser, TOKEN_RIGHT_BRACE, "Unterminated block");
    closeScope(compiler);
}

static void returnStmt(Compiler *compiler) {
    if (match(compiler->parser, TOKEN_SEMICOLON)) {
        emitReturn(compiler);
    } else {
        expression(compiler);
        consume(compiler->parser, TOKEN_SEMICOLON, "Expect semicolon ';' after expression");
        emitByte(compiler, OP_RETURN);
    }
}

static void ifStmt(Compiler *compiler) {
    expression(compiler);
    consume(compiler->parser, TOKEN_LEFT_BRACE, "Expect left brace '{' after condition");

    int thenJump = emitJump(compiler, OP_AND);
    emitByte(compiler, OP_POP);

    blockStmt(compiler);

    int elseJump = emitJump(compiler, OP_JUMP);

    patchJump(compiler, thenJump);
    emitByte(compiler, OP_POP);

    if (match(compiler->parser, TOKEN_ELSE)) {
        if (match(compiler->parser, TOKEN_IF)) {
            ifStmt(compiler);
        } else {
            consume(compiler->parser, TOKEN_LEFT_BRACE, "Expect left brace '{' after 'else'");
            blockStmt(compiler);
        }
    }

    patchJump(compiler, elseJump);
}

static void forStmt(Compiler *compiler) {
    int loopStart = compiler->function->chunk.code.count;

    if (match(compiler->parser, TOKEN_LEFT_BRACE)) {
        emitByte(compiler, OP_TRUE);
    } else {
        expression(compiler);
        consume(compiler->parser, TOKEN_LEFT_BRACE, "Expect left brace '{' after condition");
    }

    int exitJump = emitJump(compiler, OP_AND);
    emitByte(compiler, OP_POP);

    blockStmt(compiler);

    emitLoop(compiler, loopStart);

    patchJump(compiler, exitJump);
    emitByte(compiler, OP_POP);
}

static uint8_t declareVariable(Compiler *compiler, Token *identifier) {
    // Global variables are implicitly declared.
    if (compiler->scopeDepth == 0) {
        return makeIdentifierConstant(compiler, &compiler->parser->previous);
    }

    for (int i = compiler->localCount - 1; i >= 0; i--) {
        Local *local = &compiler->locals[i];
        if (local->depth != -1 && local->depth < compiler->scopeDepth) {
            break;
        }

        if (identifiersEqual(identifier, &local->identifier)) {
            syntaxError(compiler->parser, "Variable is already in scope");
        }
    }

    addLocal(compiler, *identifier);

    return 0;
}

static void initializeVariable(Compiler *compiler) {
    if (compiler->scopeDepth == 0) {
        return;
    }

    compiler->locals[compiler->localCount - 1].depth = compiler->scopeDepth;
}

static void defineVariable(Compiler *compiler, uint8_t global) {
    if (compiler->scopeDepth > 0) {
        initializeVariable(compiler);
        return;
    }

    emitByte(compiler, OP_DEFINE_GLOBAL);
    emitByte(compiler, global);
}

static void varStmt(Compiler *compiler) {
    consume(compiler->parser, TOKEN_IDENTIFIER, "Expect identifier");
    uint8_t global = declareVariable(compiler, &compiler->parser->previous);

    if (match(compiler->parser, TOKEN_EQUAL)) {
        expression(compiler);
    } else {
        emitByte(compiler, OP_NIL);
    }
    consume(compiler->parser, TOKEN_SEMICOLON, "Expect semicolon ';' after expression");

    defineVariable(compiler, global);
}

static void funStmt(Compiler *compiler) {
    consume(compiler->parser, TOKEN_IDENTIFIER, "Expect identifier");
    uint8_t global = declareVariable(compiler, &compiler->parser->previous);
    initializeVariable(compiler);

    Compiler functionCompiler;
    initCompiler(compiler->vm, compiler->parser, &functionCompiler, copyString(compiler->vm, compiler->parser->previous.chars, compiler->parser->previous.length));

    openScope(&functionCompiler);

    // The parameter list.
    consume(functionCompiler.parser, TOKEN_LEFT_PAREN, "Expect left paren '(' after identifier");
    if (!check(functionCompiler.parser, TOKEN_RIGHT_PAREN)) {
        do {
            functionCompiler.function->arity++;
            if (functionCompiler.function->arity > UINT8_MAX) {
                syntaxErrorAtCurrent(functionCompiler.parser, "Too many parameters");
            }

            consume(functionCompiler.parser, TOKEN_IDENTIFIER, "Expect identifier");
            uint8_t paramConstant = declareVariable(&functionCompiler, &functionCompiler.parser->previous);
            defineVariable(&functionCompiler, paramConstant);
        } while (match(functionCompiler.parser, TOKEN_COMMA));
    }
    consume(functionCompiler.parser, TOKEN_RIGHT_PAREN, "Expect right paren ')' after parameters");

    // The body.
    consume(functionCompiler.parser, TOKEN_LEFT_BRACE, "Expect left brace '{' after right paren ')'");
    block(&functionCompiler);
    consume(functionCompiler.parser, TOKEN_RIGHT_BRACE, "Unterminated block");

    closeScope(&functionCompiler);

    ObjFunction *function = closeCompiler(&functionCompiler);

    emitByte(compiler, OP_CLOSURE);
    emitByte(compiler, makeConstant(compiler, OBJ_VAL(function)));

    for (int i = 0; i < function->upvalueCount; i++) {
        emitByte(compiler, functionCompiler.upvalues[i].isLocal ? 1 : 0);
        emitByte(compiler, functionCompiler.upvalues[i].index);
    }

    defineVariable(compiler, global);
}

static void statement(Compiler *compiler) {
    if (match(compiler->parser, TOKEN_FUN)) {
        funStmt(compiler);
    } else if (match(compiler->parser, TOKEN_VAR)) {
        varStmt(compiler);
    } else if (match(compiler->parser, TOKEN_FOR)) {
        forStmt(compiler);
    } else if (match(compiler->parser, TOKEN_IF)) {
        ifStmt(compiler);
    } else if (match(compiler->parser, TOKEN_RETURN)) {
        returnStmt(compiler);
    } else if (match(compiler->parser, TOKEN_LEFT_BRACE)) {
        blockStmt(compiler);
    } else {
        exprStmt(compiler);
    }

    if (compiler->parser->panic) {
        synchronize(compiler->parser);
    }
}

/* VM */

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
        size_t instruction = frame->ip - closure->function->chunk.code.values - 1;

        fprintf(stderr, "line %d in '%s'\n", closure->function->chunk.lines.values[instruction], closure->function->identifier->chars);
    }

    resetStack(vm);
}

static bool valuesEqual(Value a, Value b) {
    if (a.type != b.type)
        return false;

    switch (a.type) {
        case VAL_NUMBER: {
            return AS_NUMBER(a) == AS_NUMBER(b);
        }
        case VAL_BOOL: {
            return AS_BOOL(a) == AS_BOOL(b);
        }
        case VAL_NIL: {
            return true;
        }
        case VAL_OBJ: {
            return AS_OBJ(a) == AS_OBJ(b);
        }
    }

    return false;
}

static bool valueFalsey(Value value) {
    return IS_NIL(value) || (IS_BOOL(value) && !AS_BOOL(value));
}

static bool callValue(VM *vm, Value callee, int argCount) {
#define PUSH(value) (*vm->stackTop++ = value)

    if (IS_OBJ(callee)) {
        switch (OBJ_TYPE(callee)) {
            case OBJ_NATIVE: {
                ObjNative *native = AS_NATIVE(callee);
                Value result = native->function(vm, argCount, vm->stackTop - argCount);

                vm->stackTop -= argCount + 1;

                PUSH(result);
                return true;
            }
            case OBJ_CLOSURE: {
                ObjClosure *closure = AS_CLOSURE(callee);

                if (argCount != closure->function->arity) {
                    runtimeError(vm, "Expect %d arguments but got %d", closure->function->arity, argCount);
                    return false;
                }

                if (vm->frameCount == FRAMES_MAX) {
                    runtimeError(vm, "Too many callframes");
                    return false;
                }

                CallFrame *frame = &vm->frames[vm->frameCount++];
                frame->closure = closure;
                frame->ip = closure->function->chunk.code.values;

                frame->slots = vm->stackTop - argCount - 1;
                return true;
            }

            default: {
                // Do nothing.
                ;
            }
        }
    }

    runtimeError(vm, "Cannot resolve call");

#undef PUSH

    return false;
}

static ObjUpvalue *captureUpvalue(VM *vm, Value *local) {
    ObjUpvalue *prevUpvalue = NULL;
    ObjUpvalue *upvalue = vm->upvalues;

    while (upvalue != NULL && upvalue->location > local) {
        prevUpvalue = upvalue;
        upvalue = upvalue->next;
    }

    if (upvalue != NULL && upvalue->location == local) {
        return upvalue;
    }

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

void initVM(VM *vm) {
    resetStack(vm);
    vm->objects = NULL;
    initTable(&vm->globals);
    initTable(&vm->strings);
}

void defineNative(VM *vm, const char *identifier, NativeFn native) {
#define PUSH(value) (*vm->stackTop++ = value)
#define DROP()      (vm->stackTop--)

    PUSH(OBJ_VAL(copyString(vm, identifier, (int)strlen(identifier))));
    PUSH(OBJ_VAL(allocateNative(vm, native, AS_STRING(vm->stack[0]))));
    tableSet(&vm->globals, AS_STRING(vm->stack[0]), vm->stack[1]);
    DROP();
    DROP();

#undef DROP
#undef PUSH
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

static ObjFunction *compile(VM *vm, const char *identifier, const char *source) {
    Lexer lexer;
    initLexer(&lexer, source);

    Parser parser;
    parser.lexer = &lexer;
    parser.hadError = false;
    parser.panic = false;

    Compiler compiler;
    initCompiler(vm, &parser, &compiler, copyString(vm, identifier, (int)strlen(identifier)));

    advance(vm->compiler->parser);
    while (!match(vm->compiler->parser, TOKEN_EOF)) {
        statement(vm->compiler);
    }

    ObjFunction *function = closeCompiler(vm->compiler);

    return compiler.parser->hadError ? NULL : function;
}

static EvalResult run(VM *vm, ObjFunction *function) {
#define PUSH(value)     (*vm->stackTop++ = value)
#define POP()           (*(--vm->stackTop))
#define DROP()          (vm->stackTop--)
#define PEEK1()         (*(vm->stackTop - 1))
#define PEEK2()         (*(vm->stackTop - 2))
#define PEEKN(n)        (*(vm->stackTop - 1 - n))
#define READ_BYTE()     (*frame->ip++)
#define READ_SHORT()    (frame->ip += 2, (uint16_t)((frame->ip[-2] << 8) | frame->ip[-1]))
#define READ_CONSTANT() (frame->closure->function->chunk.constants.values[READ_BYTE()])
#define READ_STRING()   AS_STRING(READ_CONSTANT())

    if (function == NULL) {
        return EVAL_SYNTAX_ERROR;
    }

    PUSH(OBJ_VAL(function));
    ObjClosure *closure = allocateClosure(vm, function);
    DROP();
    if (!callValue(vm, PUSH(OBJ_VAL(closure)), 0)) {
        return EVAL_RUNTIME_ERROR;
    }

    CallFrame *frame = &vm->frames[vm->frameCount - 1];

    for (;;) {
#ifdef DEBUG_PRINT_STACK
        printStack(vm);
#endif
#ifdef DEBUG_TRACE_EXECUTION
        disassembleInstruction(vm, &frame->closure->function->chunk, (int)(frame->ip - frame->closure->function->chunk.code.values));
#endif

        uint8_t instruction;
        switch (instruction = READ_BYTE()) {
            case OP_CONSTANT: {
                PUSH(READ_CONSTANT());
                break;
            }
            case OP_NIL: {
                PUSH(NIL_VAL);
                break;
            }
            case OP_TRUE: {
                PUSH(BOOL_VAL(true));
                break;
            }
            case OP_FALSE: {
                PUSH(BOOL_VAL(false));
                break;
            }
            case OP_POP: {
                DROP();
                break;
            }
            case OP_GET_LOCAL: {
                PUSH(frame->slots[READ_BYTE()]);
                break;
            }
            case OP_SET_LOCAL: {
                frame->slots[READ_BYTE()] = PEEK1();
                break;
            }
            case OP_GET_UPVALUE: {
                PUSH(*frame->closure->upvalues[READ_BYTE()]->location);
                break;
            }
            case OP_SET_UPVALUE: {
                *frame->closure->upvalues[READ_BYTE()]->location = PEEK1();
                break;
            }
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
            case OP_GREATER: {
                if (!IS_NUMBER(PEEK1()) || !IS_NUMBER(PEEK2())) {
                    runtimeError(vm, "Operands must be numbers");
                    return EVAL_RUNTIME_ERROR;
                }
                Number b = AS_NUMBER(POP());
                Number a = AS_NUMBER(POP());
                PUSH(BOOL_VAL(a > b));
                break;
            }
            case OP_GREATER_EQUAL: {
                if (!IS_NUMBER(PEEK1()) || !IS_NUMBER(PEEK2())) {
                    runtimeError(vm, "Operands must be numbers");
                    return EVAL_RUNTIME_ERROR;
                }
                Number b = AS_NUMBER(POP());
                Number a = AS_NUMBER(POP());
                PUSH(BOOL_VAL(a >= b));
                break;
            }
            case OP_LESS: {
                if (!IS_NUMBER(PEEK1()) || !IS_NUMBER(PEEK2())) {
                    runtimeError(vm, "Operands must be numbers");
                    return EVAL_RUNTIME_ERROR;
                }
                Number b = AS_NUMBER(POP());
                Number a = AS_NUMBER(POP());
                PUSH(BOOL_VAL(a < b));
                break;
            }
            case OP_LESS_EQUAL: {
                if (!IS_NUMBER(PEEK1()) || !IS_NUMBER(PEEK2())) {
                    runtimeError(vm, "Operands must be numbers");
                    return EVAL_RUNTIME_ERROR;
                }
                Number b = AS_NUMBER(POP());
                Number a = AS_NUMBER(POP());
                PUSH(BOOL_VAL(a <= b));
                break;
            }
            case OP_ADD: {
                if (!IS_NUMBER(PEEK1()) || !IS_NUMBER(PEEK2())) {
                    runtimeError(vm, "Operands must be numbers");
                    return EVAL_RUNTIME_ERROR;
                }
                Number b = AS_NUMBER(POP());
                Number a = AS_NUMBER(POP());
                PUSH(NUMBER_VAL(a + b));
                break;
            }
            case OP_SUBTRACT: {
                if (!IS_NUMBER(PEEK1()) || !IS_NUMBER(PEEK2())) {
                    runtimeError(vm, "Operands must be numbers");
                    return EVAL_RUNTIME_ERROR;
                }
                Number b = AS_NUMBER(POP());
                Number a = AS_NUMBER(POP());
                PUSH(NUMBER_VAL(a - b));
                break;
            }
            case OP_MULTIPLY: {
                if (!IS_NUMBER(PEEK1()) || !IS_NUMBER(PEEK2())) {
                    runtimeError(vm, "Operands must be numbers");
                    return EVAL_RUNTIME_ERROR;
                }
                Number b = AS_NUMBER(POP());
                Number a = AS_NUMBER(POP());
                PUSH(NUMBER_VAL(a * b));
                break;
            }
            case OP_DIVIDE: {
                if (!IS_NUMBER(PEEK1()) || !IS_NUMBER(PEEK2())) {
                    runtimeError(vm, "Operands must be numbers");
                    return EVAL_RUNTIME_ERROR;
                }
                Number b = AS_NUMBER(POP());
                Number a = AS_NUMBER(POP());
                PUSH(NUMBER_VAL(a / b));
                break;
            }
            case OP_NOT: {
                vm->stackTop[-1] = BOOL_VAL(valueFalsey(PEEK1()));
                break;
            }
            case OP_NEGATE: {
                if (!IS_NUMBER(PEEK1())) {
                    runtimeError(vm, "Operand must be a number");
                    return EVAL_RUNTIME_ERROR;
                }
                vm->stackTop[-1] = NUMBER_VAL(-AS_NUMBER(PEEK1()));
                break;
            }
            case OP_CONCAT: {
                ObjString *b = stringifyValue(vm, PEEK1());
                ObjString *a = stringifyValue(vm, PEEK2());

                int length = a->length + b->length;
                char *chars = ALLOCATE_ARRAY(char, length + 1);
                memcpy(chars, a->chars, a->length);
                memcpy(chars + a->length, b->chars, b->length);
                chars[length] = '\0';

                ObjString *c = takeString(vm, chars, length);
                DROP();
                DROP();
                PUSH(OBJ_VAL(c));
                break;
            }
            case OP_LENGTH: {
                if (!IS_STRING(PEEK1())) {
                    runtimeError(vm, "Operand must be a string");
                    return EVAL_RUNTIME_ERROR;
                }
                ObjString *a = AS_STRING(PEEK1());
                int length = a->length;
                DROP();
                PUSH(NUMBER_VAL(length));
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

    return EVAL_OK;
}

/* Interpreter */

EvalResult eval(VM *vm, const char *identifier, const char *source) {
    return run(vm, compile(vm, identifier, source));
}
