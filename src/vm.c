#include "vm.h"

#include <math.h>

#include "memory.h"

#ifdef DEBUG
    #include "debug.h"
#endif

/* VM */

static void resetStack(VM *vm) {
    vm->stackTop = vm->stack;
    vm->frameCount = 0;
    vm->handlerCount = 0;
    // Keep track of open upvalues (the ones that still on the stack)
    vm->upvalues = NULL;
}

// Report a runtime error with a stack trace through the error callback. The
// stack is unwound later, by whoever started running code (see noxCall).
static void runtimeError(VM *vm, const char *message, ...) {
    char buffer[sizeof(vm->errorMessage)];

    va_list args;
    va_start(args, message);
    int length = vsnprintf(buffer, sizeof(buffer) - 1, message, args);
    va_end(args);

    if (length < 0) {
        length = 0;
    } else if (length > (int)sizeof(buffer) - 2) {
        length = (int)sizeof(buffer) - 2;
    }
    // Inside a try block the error is caught, not reported: keep its message
    // (without the final period) for the try's else block.
    if (vm->handlerCount > 0) {
        buffer[length] = '\0';
        vm->errorValue = NIL_VAL;
        vm->errorValue = OBJ_VAL(noxCopyString(vm, buffer, length));
        vm->errorState = ERROR_RAISED;
        return;
    }

    buffer[length] = '.';
    buffer[length + 1] = '\0';

    vm->config.error(vm, NOX_ERROR_RUNTIME, NULL, -1, buffer);

    for (int i = vm->frameCount - 1; i >= 0; i--) {
        // Deep recursion would print thousands of identical lines: show only
        // the innermost and outermost frames.
        if (vm->frameCount > 20 && i == vm->frameCount - 11) {
            snprintf(buffer, sizeof(buffer), "... %d more frames ...", vm->frameCount - 20);
            vm->config.error(vm, NOX_ERROR_TRACE, NULL, -1, buffer);
            i = 10;
        }

        CallFrame *frame = &vm->frames[i];
        ObjFunction *function = frame->closure->function;

        // -1 because the IP is sitting on the next instruction to be executed.
        size_t instruction = frame->ip - function->chunk.code.values - 1;

        vm->config.error(vm, NOX_ERROR_TRACE, function->identifier->chars, function->chunk.lines.values[instruction], NULL);
    }

    vm->errorState = ERROR_RAISED;
}

// Raise an error whose value is [value] (from error() or nox_raise). Caught,
// the try's else block receives the value itself; uncaught, it is reported as a
// runtime error with the value's string form as the message.
static void raiseValue(VM *vm, Value value) {
    vm->errorValue = value;  // Also keeps it alive while it is stringified.
    if (vm->handlerCount > 0) {
        vm->errorState = ERROR_RAISED;
        return;
    }

    ObjString *message = noxStringifyValue(vm, value);
    int length = message->length;
    if (length > 0 && message->chars[length - 1] == '.') {
        length--;  // runtimeError adds the period.
    }
    runtimeError(vm, "%.*s", length, message->chars);
    vm->errorValue = NIL_VAL;
}

// Grow one of the VM's own stacks. This never starts a garbage collection, so
// pushing a value to keep it alive is always safe, even when the push has to
// grow the stack.
static void *growStack(VM *vm, void *pointer, size_t oldSize, size_t newSize) {
    void *result = noxRawReallocate(vm, pointer, newSize);
    vm->bytesAllocated += newSize - oldSize;
    return result;
}

bool noxEnsureStack(VM *vm, int needed) {
    int used = (int)(vm->stackTop - vm->stack);
    if (used + needed <= vm->stackCapacity) {
        return true;
    }

    if (used + needed > STACK_MAX) {
        runtimeError(vm, "Stack overflow");
        return false;
    }

    int capacity = vm->stackCapacity;
    while (capacity < used + needed) {
        capacity *= 2;
    }
    if (capacity > STACK_MAX) {
        capacity = STACK_MAX;
    }

    // Growing moves the stack, so every pointer into it (stackTop, frame
    // slots, open upvalues) is rebased by its offset from the start.
    uintptr_t oldStack = (uintptr_t)vm->stack;
    vm->stack = (Value *)growStack(vm, vm->stack, sizeof(Value) * vm->stackCapacity, sizeof(Value) * capacity);
    vm->stackCapacity = capacity;

#define REBASE(pointer) (vm->stack + (((uintptr_t)(pointer) - oldStack) / sizeof(Value)))
    vm->stackTop = REBASE(vm->stackTop);
    for (int i = 0; i < vm->frameCount; i++) {
        vm->frames[i].slots = REBASE(vm->frames[i].slots);
    }
    for (ObjUpvalue *upvalue = vm->upvalues; upvalue != NULL; upvalue = upvalue->next) {
        upvalue->location = REBASE(upvalue->location);
    }
#undef REBASE

    return true;
}

static bool callNative(VM *vm, ObjNative *native, int argCount) {
    if (vm->nativeDepth >= NOX_MAX_NATIVE_DEPTH) {
        runtimeError(vm, "Too many nested native calls");
        return false;
    }

    if (!noxEnsureStack(vm, NOX_MIN_STACK)) {
        return false;
    }

    // The native's window starts at its first argument. Use offsets, not
    // pointers: the native may grow (and so move) the stack.
    int calleeSlot = (int)(vm->stackTop - vm->stack) - argCount - 1;
    int savedApiStart = vm->apiStart;
    ObjNative *savedNative = vm->native;

    vm->apiStart = calleeSlot + 1;
    vm->native = native;
    vm->nativeDepth++;

    int results = native->function(vm, argCount);

    vm->nativeDepth--;
    vm->native = savedNative;
    vm->apiStart = savedApiStart;

    if (vm->errorState == ERROR_PENDING) {
        if (vm->errorHasValue) {
            vm->errorHasValue = false;
            raiseValue(vm, vm->errorValue);
        } else {
            runtimeError(vm, "%s", vm->errorMessage);
        }
        return false;
    }
    if (vm->errorState == ERROR_RAISED) {
        // A nox_call inside the native failed and was already reported.
        return false;
    }

    Value result = results > 0 && vm->stackTop > vm->stack + calleeSlot + 1 ? vm->stackTop[-1] : NIL_VAL;
    vm->stackTop = vm->stack + calleeSlot;
    *vm->stackTop++ = result;
    return true;
}

static bool callValue(VM *vm, Value callee, int argCount) {
    if (IS_OBJ(callee)) {
        switch (OBJ_TYPE(callee)) {
            case OBJ_NATIVE: {
                return callNative(vm, AS_NATIVE(callee), argCount);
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

                if (vm->frameCount == vm->frameCapacity) {
                    int capacity = vm->frameCapacity * 2;
                    vm->frames = (CallFrame *)growStack(vm, vm->frames, sizeof(CallFrame) * vm->frameCapacity, sizeof(CallFrame) * capacity);
                    vm->frameCapacity = capacity;
                }

                // The callee and its arguments are already on the stack.
                if (!noxEnsureStack(vm, closure->function->maxSlots - (argCount + 1))) {
                    return false;
                }

                CallFrame *frame = &vm->frames[vm->frameCount++];
                frame->closure = closure;
                frame->ip = closure->function->chunk.code.values;

                frame->slots = vm->stackTop - argCount - 1;
                frame->module = NULL;
                return true;
            }

            default: {
                // Do nothing.
                ;
            }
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

    if (upvalue != NULL && upvalue->location == local) {
        return upvalue;
    }

    ObjUpvalue *createdUpvalue = noxNewUpvalue(vm, local);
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

void noxInitVM(VM *vm, const NoxConfig *config) {
    vm->config = *config;

    // Every field the garbage collector looks at must be valid before the
    // first allocation, since any allocation may start a collection.
    vm->compiler = NULL;
    vm->objects = NULL;
    vm->bytesAllocated = 0;
    vm->nextGC = GC_MIN_HEAP;
    vm->grayStack = NULL;
    vm->grayCount = 0;
    vm->grayCapacity = 0;
    vm->handles = NULL;

    vm->apiStart = 0;
    vm->native = NULL;
    vm->nativeDepth = 0;
    vm->errorState = ERROR_NONE;
    vm->errorMessage[0] = '\0';
    vm->errorValue = NIL_VAL;
    vm->errorHasValue = false;
    vm->handlerCount = 0;
    vm->randomState = 0x9e3779b97f4a7c15ULL;

    vm->stack = NULL;
    vm->stackCapacity = 0;
    vm->frames = NULL;
    vm->frameCapacity = 0;
    resetStack(vm);

    noxInitTable(&vm->globals);
    noxInitTable(&vm->strings);
    noxInitTable(&vm->modules);

    vm->stack = (Value *)growStack(vm, NULL, 0, sizeof(Value) * STACK_INITIAL);
    vm->stackCapacity = STACK_INITIAL;
    vm->frames = (CallFrame *)growStack(vm, NULL, 0, sizeof(CallFrame) * FRAMES_INITIAL);
    vm->frameCapacity = FRAMES_INITIAL;
    resetStack(vm);
}

void noxPush(VM *vm, Value value) {
    if (noxEnsureStack(vm, 1)) {
        *vm->stackTop++ = value;
    }
}

Value noxPop(VM *vm) {
    return *(--vm->stackTop);
}

void noxFreeVM(VM *vm) {
    while (vm->handles != NULL) {
        NoxHandle *next = vm->handles->next;
        noxRawReallocate(vm, vm->handles, 0);
        vm->handles = next;
    }

    noxRawReallocate(vm, vm->stack, 0);
    noxRawReallocate(vm, vm->frames, 0);

    noxFreeTable(vm, &vm->globals);
    noxFreeTable(vm, &vm->strings);
    noxFreeTable(vm, &vm->modules);

    Obj *objects = vm->objects;
    while (objects != NULL) {
        Obj *next = objects->next;
        noxFreeObject(vm, objects);
        objects = next;
    }

    noxRawReallocate(vm, vm->grayStack, 0);
}

// Run until the frame count drops back to [baseFrame].
/* Indexing */

// Turns an index into a position in [0, count), or [0, count] when allowEnd is
// set (assigning one past the end of a list appends). Negative indexes count
// from the end.
static const char *toPosition(Value key, int count, bool allowEnd, bool isString, int *position) {
    static const char *const notInteger[] = {"List index must be an integer", "String index must be an integer"};
    static const char *const outOfBounds[] = {"List index out of bounds", "String index out of bounds"};
    int kind = isString ? 1 : 0;

    if (!IS_NUMBER(key)) {
        return notInteger[kind];
    }

    Number number = AS_NUMBER(key);
    if (number != floor(number)) {
        return notInteger[kind];
    }
    if (number < 0) {
        number += count;
    }
    if (number < 0 || number > count || (number == count && !allowEnd)) {
        return outOfBounds[kind];
    }

    *position = (int)number;
    return NULL;
}

const char *noxGetIndex(VM *vm, Value object, Value key, Value *result) {
    if (IS_LIST(object)) {
        ObjList *list = AS_LIST(object);
        int position;
        const char *error = toPosition(key, list->items.count, false, false, &position);
        if (error != NULL) {
            return error;
        }
        *result = list->items.values[position];
        return NULL;
    }

    if (IS_MAP(object)) {
        if (!noxMapGet(AS_MAP(object), key, result)) {
            *result = NIL_VAL;
        }
        return NULL;
    }

    if (IS_STRING(object)) {
        ObjString *string = AS_STRING(object);
        int position;
        const char *error = toPosition(key, string->length, false, true, &position);
        if (error != NULL) {
            return error;
        }
        *result = OBJ_VAL(noxCopyString(vm, string->chars + position, 1));
        return NULL;
    }

    return "Only lists, maps and strings can be indexed";
}

const char *noxSetIndex(VM *vm, Value object, Value key, Value value) {
    if (IS_LIST(object)) {
        ObjList *list = AS_LIST(object);
        int position;
        const char *error = toPosition(key, list->items.count, true, false, &position);
        if (error != NULL) {
            return error;
        }
        if (position == list->items.count) {
            noxWriteValueArray(vm, &list->items, value);
        } else {
            list->items.values[position] = value;
        }
        return NULL;
    }

    if (IS_MAP(object)) {
        if (IS_NIL(key)) {
            return "Map key cannot be nil";
        }
        if (!noxIsValidMapKey(key)) {
            return "Map key cannot be NaN";
        }
        noxMapSet(vm, AS_MAP(object), key, value);
        return NULL;
    }

    return "Only lists and maps support index assignment";
}

static NoxResult run(VM *vm, int baseFrame) {
#define PUSH(value)     (*vm->stackTop++ = value)
#define POP()           (*(--vm->stackTop))
#define DROP()          (vm->stackTop--)
#define PEEK1()         (*(vm->stackTop - 1))
#define PEEK2()         (*(vm->stackTop - 2))
#define PEEKN(n)        (*(vm->stackTop - 1 - n))
#define READ_BYTE()     (*frame->ip++)
#define READ_SHORT()    (frame->ip += 2, (uint16_t)((frame->ip[-2] << 8) | frame->ip[-1]))
#define READ_CONSTANT() (frame->closure->function->chunk.constants.values[READ_SHORT()])
#define READ_STRING()   AS_STRING(READ_CONSTANT())

    CallFrame *frame = &vm->frames[vm->frameCount - 1];

dispatch:
    for (;;) {
#ifdef DEBUG_PRINT_STACK
        noxPrintStack(vm);
#endif
#ifdef DEBUG_TRACE_EXECUTION
        noxDisassembleInstruction(vm, &frame->closure->function->chunk, (int)(frame->ip - frame->closure->function->chunk.code.values));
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
                if (!noxTableGet(&vm->globals, identifier, &value)) {
                    runtimeError(vm, "Undefined variable '%s'", identifier->chars);
                    goto handleError;
                }
                PUSH(value);
                break;
            }
            case OP_DEFINE_GLOBAL: {
                ObjString *identifier = READ_STRING();
                noxTableSet(vm, &vm->globals, identifier, PEEK1());
                DROP();
                break;
            }
            case OP_SET_GLOBAL: {
                ObjString *identifier = READ_STRING();
                if (noxTableSet(vm, &vm->globals, identifier, PEEK1())) {
                    noxTableDel(&vm->globals, identifier);
                    runtimeError(vm, "Undefined variable '%s'", identifier->chars);
                    goto handleError;
                }
                break;
            }
            case OP_EQUAL: {
                Value b = POP();
                Value a = POP();
                PUSH(BOOL_VAL(noxValuesEqual(a, b)));
                break;
            }
            case OP_NOT_EQUAL: {
                Value b = POP();
                Value a = POP();
                PUSH(BOOL_VAL(!noxValuesEqual(a, b)));
                break;
            }
            case OP_GREATER: {
                if (!IS_NUMBER(PEEK1()) || !IS_NUMBER(PEEK2())) {
                    runtimeError(vm, "Operands must be numbers");
                    goto handleError;
                }
                Number b = AS_NUMBER(POP());
                Number a = AS_NUMBER(POP());
                PUSH(BOOL_VAL(a > b));
                break;
            }
            case OP_GREATER_EQUAL: {
                if (!IS_NUMBER(PEEK1()) || !IS_NUMBER(PEEK2())) {
                    runtimeError(vm, "Operands must be numbers");
                    goto handleError;
                }
                Number b = AS_NUMBER(POP());
                Number a = AS_NUMBER(POP());
                PUSH(BOOL_VAL(a >= b));
                break;
            }
            case OP_LESS: {
                if (!IS_NUMBER(PEEK1()) || !IS_NUMBER(PEEK2())) {
                    runtimeError(vm, "Operands must be numbers");
                    goto handleError;
                }
                Number b = AS_NUMBER(POP());
                Number a = AS_NUMBER(POP());
                PUSH(BOOL_VAL(a < b));
                break;
            }
            case OP_LESS_EQUAL: {
                if (!IS_NUMBER(PEEK1()) || !IS_NUMBER(PEEK2())) {
                    runtimeError(vm, "Operands must be numbers");
                    goto handleError;
                }
                Number b = AS_NUMBER(POP());
                Number a = AS_NUMBER(POP());
                PUSH(BOOL_VAL(a <= b));
                break;
            }
            case OP_ADD: {
                if (!IS_NUMBER(PEEK1()) || !IS_NUMBER(PEEK2())) {
                    runtimeError(vm, "Operands must be numbers");
                    goto handleError;
                }
                Number b = AS_NUMBER(POP());
                Number a = AS_NUMBER(POP());
                PUSH(NUMBER_VAL(a + b));
                break;
            }
            case OP_SUBTRACT: {
                if (!IS_NUMBER(PEEK1()) || !IS_NUMBER(PEEK2())) {
                    runtimeError(vm, "Operands must be numbers");
                    goto handleError;
                }
                Number b = AS_NUMBER(POP());
                Number a = AS_NUMBER(POP());
                PUSH(NUMBER_VAL(a - b));
                break;
            }
            case OP_MULTIPLY: {
                if (!IS_NUMBER(PEEK1()) || !IS_NUMBER(PEEK2())) {
                    runtimeError(vm, "Operands must be numbers");
                    goto handleError;
                }
                Number b = AS_NUMBER(POP());
                Number a = AS_NUMBER(POP());
                PUSH(NUMBER_VAL(a * b));
                break;
            }
            case OP_DIVIDE: {
                if (!IS_NUMBER(PEEK1()) || !IS_NUMBER(PEEK2())) {
                    runtimeError(vm, "Operands must be numbers");
                    goto handleError;
                }
                Number b = AS_NUMBER(POP());
                Number a = AS_NUMBER(POP());
                PUSH(NUMBER_VAL(a / b));
                break;
            }
            case OP_MODULO: {
                if (!IS_NUMBER(PEEK1()) || !IS_NUMBER(PEEK2())) {
                    runtimeError(vm, "Operands must be numbers");
                    goto handleError;
                }
                Number b = AS_NUMBER(POP());
                Number a = AS_NUMBER(POP());
                // Floored modulo: the result takes the sign of the divisor.
                Number r = fmod(a, b);
                if (r != 0 && ((r < 0) != (b < 0))) {
                    r += b;
                } else if (r == 0) {
                    r = 0.0;  // Normalize -0 so `-6 % 3` prints 0.
                }
                PUSH(NUMBER_VAL(r));
                break;
            }
            case OP_POWER: {
                if (!IS_NUMBER(PEEK1()) || !IS_NUMBER(PEEK2())) {
                    runtimeError(vm, "Operands must be numbers");
                    goto handleError;
                }
                Number b = AS_NUMBER(POP());
                Number a = AS_NUMBER(POP());
                PUSH(NUMBER_VAL(pow(a, b)));
                break;
            }
            case OP_NOT: {
                vm->stackTop[-1] = BOOL_VAL(noxValueFalsey(PEEK1()));
                break;
            }
            case OP_NEGATE: {
                if (!IS_NUMBER(PEEK1())) {
                    runtimeError(vm, "Operand must be a number");
                    goto handleError;
                }
                vm->stackTop[-1] = NUMBER_VAL(-AS_NUMBER(PEEK1()));
                break;
            }
            case OP_CONCAT: {
                // Replace the operands with their string forms in place, so
                // the new strings stay reachable while the result is built.
                vm->stackTop[-1] = OBJ_VAL(noxStringifyValue(vm, PEEK1()));
                vm->stackTop[-2] = OBJ_VAL(noxStringifyValue(vm, PEEK2()));
                ObjString *b = AS_STRING(PEEK1());
                ObjString *a = AS_STRING(PEEK2());

                int length = a->length + b->length;
                char *chars = ALLOCATE_ARRAY(vm, char, length + 1);
                memcpy(chars, a->chars, a->length);
                memcpy(chars + a->length, b->chars, b->length);
                chars[length] = '\0';

                ObjString *c = noxTakeString(vm, chars, length);
                DROP();
                DROP();
                PUSH(OBJ_VAL(c));
                break;
            }
            case OP_LENGTH: {
                Value a = PEEK1();
                int length;
                if (IS_STRING(a)) {
                    length = AS_STRING(a)->length;
                } else if (IS_LIST(a)) {
                    length = AS_LIST(a)->items.count;
                } else if (IS_MAP(a)) {
                    length = AS_MAP(a)->live;
                } else {
                    runtimeError(vm, "Operand must be a string, list or map");
                    goto handleError;
                }
                vm->stackTop[-1] = NUMBER_VAL(length);
                break;
            }
            case OP_NEW_LIST: {
                ObjList *list = noxNewList(vm);
                PUSH(OBJ_VAL(list));
                break;
            }
            case OP_LIST_APPEND: {
                // The list stays on the stack below the value while it grows.
                noxWriteValueArray(vm, &AS_LIST(PEEK2())->items, PEEK1());
                DROP();
                break;
            }
            case OP_NEW_MAP: {
                ObjMap *map = noxNewMap(vm);
                PUSH(OBJ_VAL(map));
                break;
            }
            case OP_MAP_INSERT: {
                const char *error = noxSetIndex(vm, PEEKN(2), PEEK2(), PEEK1());
                if (error != NULL) {
                    runtimeError(vm, "%s", error);
                    goto handleError;
                }
                DROP();
                DROP();
                break;
            }
            case OP_GET_INDEX: {
                Value result;
                const char *error = noxGetIndex(vm, PEEK2(), PEEK1(), &result);
                if (error != NULL) {
                    runtimeError(vm, "%s", error);
                    goto handleError;
                }
                DROP();
                vm->stackTop[-1] = result;
                break;
            }
            case OP_SET_INDEX: {
                const char *error = noxSetIndex(vm, PEEKN(2), PEEK2(), PEEK1());
                if (error != NULL) {
                    runtimeError(vm, "%s", error);
                    goto handleError;
                }
                // Like any assignment, this leaves the assigned value.
                vm->stackTop[-3] = PEEK1();
                DROP();
                DROP();
                break;
            }
            case OP_FOR_ITER: {
                Value *iterable = &frame->slots[READ_BYTE()];
                Value *state = iterable + 1;  // The position, a hidden local too.
                int names = READ_BYTE();
                uint16_t offset = READ_SHORT();
                int position = (int)AS_NUMBER(*state);

                if (IS_LIST(*iterable)) {
                    ObjList *list = AS_LIST(*iterable);
                    if (position >= list->items.count) {
                        frame->ip += offset;
                        break;
                    }
                    if (names == 2) {
                        PUSH(NUMBER_VAL(position));
                    }
                    PUSH(list->items.values[position]);
                    *state = NUMBER_VAL(position + 1);
                } else if (IS_MAP(*iterable)) {
                    Value key, value;
                    if (!noxMapNext(AS_MAP(*iterable), &position, &key, &value)) {
                        frame->ip += offset;
                        break;
                    }
                    PUSH(key);
                    if (names == 2) {
                        PUSH(value);
                    }
                    *state = NUMBER_VAL(position);
                } else if (IS_STRING(*iterable)) {
                    ObjString *string = AS_STRING(*iterable);
                    if (position >= string->length) {
                        frame->ip += offset;
                        break;
                    }
                    if (names == 2) {
                        PUSH(NUMBER_VAL(position));
                    }
                    ObjString *character = noxCopyString(vm, string->chars + position, 1);
                    PUSH(OBJ_VAL(character));
                    *state = NUMBER_VAL(position + 1);
                } else {
                    runtimeError(vm, "Can only iterate over lists, maps and strings");
                    goto handleError;
                }
                break;
            }
            case OP_IMPORT: {
                ObjString *name = READ_STRING();

                Value cached;
                if (noxTableGet(&vm->modules, name, &cached)) {
                    PUSH(cached);
                    break;
                }

                for (int i = 0; i < vm->frameCount; i++) {
                    if (vm->frames[i].module == name) {
                        runtimeError(vm, "Cyclic import of module '%s'", name->chars);
                        goto handleError;
                    }
                }

                if (vm->config.load == NULL) {
                    runtimeError(vm, "Cannot import module '%s' without a module loader", name->chars);
                    goto handleError;
                }

                // The loader pushes the source in an API window of its own.
                int base = (int)(vm->stackTop - vm->stack);
                int savedApiStart = vm->apiStart;
                vm->apiStart = base;
                bool found = vm->config.load(vm, name->chars);
                vm->apiStart = savedApiStart;

                if (vm->errorState == ERROR_PENDING) {
                    vm->stackTop = vm->stack + base;
                    if (vm->errorHasValue) {
                        vm->errorHasValue = false;
                        raiseValue(vm, vm->errorValue);
                    } else {
                        runtimeError(vm, "%s", vm->errorMessage);
                    }
                    goto handleError;
                }

                Value source = vm->stackTop > vm->stack + base ? vm->stackTop[-1] : NIL_VAL;
                vm->stackTop = vm->stack + base;
                if (!found || !IS_STRING(source)) {
                    runtimeError(vm, "Cannot find module '%s'", name->chars);
                    goto handleError;
                }

                // Keep the source alive while compiling, then replace it with
                // the module's function and closure.
                PUSH(source);
                ObjFunction *function = noxCompileModule(vm, name->chars, AS_STRING(source)->chars);
                if (function == NULL) {
                    DROP();
                    runtimeError(vm, "Cannot compile module '%s'", name->chars);
                    goto handleError;
                }
                vm->stackTop[-1] = OBJ_VAL(function);
                ObjClosure *closure = noxNewClosure(vm, function);
                vm->stackTop[-1] = OBJ_VAL(closure);

                if (!callValue(vm, OBJ_VAL(closure), 0)) {
                    goto handleError;
                }
                frame = &vm->frames[vm->frameCount - 1];
                frame->module = name;
                break;
            }
            case OP_TRY: {
                uint16_t offset = READ_SHORT();
                if (vm->handlerCount == NOX_MAX_TRY) {
                    runtimeError(vm, "Too many nested try blocks");
                    goto handleError;
                }
                TryHandler *handler = &vm->handlers[vm->handlerCount++];
                handler->frameCount = vm->frameCount;
                handler->stackSlot = (int)(vm->stackTop - vm->stack);
                handler->ip = frame->ip + offset;
                break;
            }
            case OP_END_TRY: {
                vm->handlerCount--;
                break;
            }
            case OP_DUP2: {
                Value a = PEEK2();
                Value b = PEEK1();
                PUSH(a);
                PUSH(b);
                break;
            }
            case OP_JUMP: {
                uint16_t offset = READ_SHORT();
                frame->ip += offset;
                break;
            }
            case OP_AND: {
                uint16_t offset = READ_SHORT();
                if (noxValueFalsey(PEEK1()))
                    frame->ip += offset;

                break;
            }
            case OP_OR: {
                uint16_t offset = READ_SHORT();
                if (!noxValueFalsey(PEEK1()))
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
                    goto handleError;
                }

                frame = &vm->frames[vm->frameCount - 1];
                break;
            }
            case OP_CLOSURE: {
                ObjFunction *function = AS_FUNCTION(READ_CONSTANT());
                PUSH(OBJ_VAL(function));
                ObjClosure *closure = noxNewClosure(vm, function);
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
                ObjString *module = frame->module;

                closeUpvalues(vm, frame->slots);

                vm->frameCount--;
                // Returning from inside try blocks leaves them.
                while (vm->handlerCount > 0 && vm->handlers[vm->handlerCount - 1].frameCount > vm->frameCount) {
                    vm->handlerCount--;
                }
                vm->stackTop = frame->slots;
                PUSH(result);

                // A module's top level finished: remember what it returned.
                // The result is on the stack while the table grows.
                if (module != NULL) {
                    noxTableSet(vm, &vm->modules, module, result);
                }

                if (vm->frameCount == baseFrame) {
                    return NOX_OK;
                }

                frame = &vm->frames[vm->frameCount - 1];
                break;
            }
        }
    }

handleError:
    // Resume at the innermost try block, if it was entered by this run: one
    // further out belongs to an outer run, reached once the natives between
    // them return.
    if (vm->handlerCount > 0 && vm->handlers[vm->handlerCount - 1].frameCount > baseFrame) {
        TryHandler *handler = &vm->handlers[--vm->handlerCount];
        closeUpvalues(vm, vm->stack + handler->stackSlot);
        vm->frameCount = handler->frameCount;
        frame = &vm->frames[vm->frameCount - 1];
        vm->stackTop = vm->stack + handler->stackSlot;
        frame->ip = handler->ip;

        Value error = vm->errorValue;
        vm->errorValue = NIL_VAL;
        vm->errorState = ERROR_NONE;
        PUSH(error);
        goto dispatch;
    }

    return NOX_RUNTIME_ERROR;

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

    return NOX_OK;
}

/* Interpreter */

NoxResult noxCall(VM *vm, int argCount) {
    if (vm->nativeDepth == 0) {
        vm->errorState = ERROR_NONE;
        vm->errorValue = NIL_VAL;
        vm->errorHasValue = false;
    }

    int calleeSlot = (int)(vm->stackTop - vm->stack) - argCount - 1;
    int baseFrame = vm->frameCount;
    int savedApiStart = vm->apiStart;

    bool ok = callValue(vm, vm->stack[calleeSlot], argCount);
    if (ok && vm->frameCount > baseFrame) {
        ok = run(vm, baseFrame) == NOX_OK;
    }

    if (!ok) {
        // Unwind everything this call started.
        closeUpvalues(vm, vm->stack + calleeSlot);
        vm->frameCount = baseFrame;
        vm->stackTop = vm->stack + calleeSlot;
        while (vm->handlerCount > 0 && vm->handlers[vm->handlerCount - 1].frameCount > baseFrame) {
            vm->handlerCount--;
        }
        vm->apiStart = savedApiStart;

        // Inside a native function the error keeps unwinding once the native
        // returns; at the top level it ends here.
        if (vm->nativeDepth > 0) {
            vm->errorState = ERROR_RAISED;
        } else {
            vm->errorState = ERROR_NONE;
            vm->errorValue = NIL_VAL;
        }
        return NOX_RUNTIME_ERROR;
    }

    return NOX_OK;
}

NoxResult noxInterpret(VM *vm, const char *identifier, const char *source) {
    // Reserve room up front, so that pushing the compiled function cannot
    // allocate (and collect it) before it is on the stack.
    if (!noxEnsureStack(vm, 2)) {
        return NOX_RUNTIME_ERROR;
    }

    ObjFunction *function = noxCompile(vm, identifier, source);
    if (function == NULL) {
        return NOX_SYNTAX_ERROR;
    }

    *vm->stackTop++ = OBJ_VAL(function);
    ObjClosure *closure = noxNewClosure(vm, function);
    vm->stackTop[-1] = OBJ_VAL(closure);

    NoxResult result = noxCall(vm, 0);
    if (result == NOX_OK) {
        vm->stackTop--;  // The script's return value.
    }

    return result;
}
