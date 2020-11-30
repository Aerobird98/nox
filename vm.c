#include "vm.h"

#include "memory.h"
#include "parser.h"

#ifdef DEBUG
#include "debug.h"
#endif

VM vm;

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

void initChunk(Chunk *chunk) {
    chunk->count = 0;
    chunk->capacity = 0;
    chunk->code = NULL;
    chunk->lines = NULL;
    initValueArray(&chunk->constants);
}

void writeChunk(Chunk *chunk, uint8_t byte, int line) {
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

void freeChunk(Chunk *chunk) {
    FREE_ARRAY(uint8_t, chunk->code, chunk->capacity);
    FREE_ARRAY(int, chunk->lines, chunk->capacity);
    freeValueArray(&chunk->constants);
    initChunk(chunk);
}

int addConstant(Chunk *chunk, Value value) {
    writeValueArray(&chunk->constants, value);
    return chunk->constants.count - 1;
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

static bool call(ObjClosure *closure, int argCount) {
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
                return call(AS_CLOSURE(callee), argCount);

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
        double b = AS_NUMBER(POP());                      \
        double a = AS_NUMBER(POP());                      \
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
                if (IS_STRING(PEEK(0)) && IS_STRING(PEEK(1))) {
                    ObjString *b = AS_STRING(PEEK(0));
                    ObjString *a = AS_STRING(PEEK(1));
                    ObjString *result = concat(a, b);
                    DROP();
                    DROP();
                    PUSH(OBJ_VAL(result));
                } else {
                    runtimeError("Operands must be strings");
                    return EVAL_RUNTIME_ERROR;
                }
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
                ObjClosure *closure = allocateClosure(function);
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
