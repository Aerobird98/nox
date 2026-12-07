#include "vm.h"

#include "memory.h"

#ifdef DEBUG
    #include "debug.h"
#endif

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
        // Deep recursion would print thousands of identical lines: show only
        // the innermost and outermost frames.
        if (vm->frameCount > 20 && i == vm->frameCount - 11) {
            fprintf(stderr, "... %d more frames ...\n", vm->frameCount - 20);
            i = 10;
        }

        CallFrame *frame = &vm->frames[i];
        ObjClosure *closure = frame->closure;

        // -1 because the IP is sitting on the next instruction to be executed.
        size_t instruction = frame->ip - closure->function->chunk.code.values - 1;

        fprintf(stderr, "line %d in '%s'\n", closure->function->chunk.lines.values[instruction], closure->function->identifier->chars);
    }

    resetStack(vm);
}

// Make sure the stack can hold [needed] more values above stackTop, growing
// it if necessary. Growing moves the stack, so every pointer into it (frame
// slots, open upvalues, stackTop) is relocated.
static bool ensureStack(VM *vm, int needed) {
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

    Value *oldStack = vm->stack;
    vm->stack = GROW_ARRAY(Value, vm->stack, vm->stackCapacity, capacity);
    vm->stackCapacity = capacity;

    if (vm->stack != oldStack) {
        vm->stackTop = vm->stack + (vm->stackTop - oldStack);
        for (int i = 0; i < vm->frameCount; i++) {
            vm->frames[i].slots = vm->stack + (vm->frames[i].slots - oldStack);
        }
        for (ObjUpvalue *upvalue = vm->upvalues; upvalue != NULL; upvalue = upvalue->next) {
            upvalue->location = vm->stack + (upvalue->location - oldStack);
        }
    }

    return true;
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

                if (vm->frameCount == vm->frameCapacity) {
                    int capacity = vm->frameCapacity * 2;
                    vm->frames = GROW_ARRAY(CallFrame, vm->frames, vm->frameCapacity, capacity);
                    vm->frameCapacity = capacity;
                }

                // The callee and its arguments are already on the stack.
                if (!ensureStack(vm, closure->function->maxSlots - (argCount + 1))) {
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

void noxInitVM(VM *vm) {
    vm->compiler = NULL;

    vm->stackCapacity = STACK_INITIAL;
    vm->stack = ALLOCATE_ARRAY(Value, vm->stackCapacity);
    vm->frameCapacity = FRAMES_INITIAL;
    vm->frames = ALLOCATE_ARRAY(CallFrame, vm->frameCapacity);

    resetStack(vm);
    vm->objects = NULL;
    noxInitTable(&vm->globals);
    noxInitTable(&vm->strings);
}

void noxDefineNative(VM *vm, const char *identifier, NativeFn native) {
#define PUSH(value) (*vm->stackTop++ = value)
#define DROP()      (vm->stackTop--)

    // Keep both objects on the stack while allocating, relative to the current
    // top so that this is safe to call even while the VM is running.
    if (!ensureStack(vm, 2)) {
        return;
    }

    ObjString *name = noxCopyString(vm, identifier, (int)strlen(identifier));
    PUSH(OBJ_VAL(name));
    ObjNative *function = noxNewNative(vm, native, name);
    PUSH(OBJ_VAL(function));
    noxTableSet(&vm->globals, name, OBJ_VAL(function));
    DROP();
    DROP();

#undef DROP
#undef PUSH
}

void noxFreeVM(VM *vm) {
    FREE_ARRAY(Value, vm->stack, vm->stackCapacity);
    FREE_ARRAY(CallFrame, vm->frames, vm->frameCapacity);

    noxFreeTable(&vm->globals);
    noxFreeTable(&vm->strings);

    Obj *objects = vm->objects;
    while (objects != NULL) {
        Obj *next = objects->next;
        noxFreeObject(objects);
        objects = next;
    }
}

static NoxResult run(VM *vm, ObjFunction *function) {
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

    if (function == NULL) {
        return NOX_SYNTAX_ERROR;
    }

    if (!ensureStack(vm, 1)) {
        return NOX_RUNTIME_ERROR;
    }

    PUSH(OBJ_VAL(function));
    ObjClosure *closure = noxNewClosure(vm, function);
    DROP();
    if (!callValue(vm, PUSH(OBJ_VAL(closure)), 0)) {
        return NOX_RUNTIME_ERROR;
    }

    CallFrame *frame = &vm->frames[vm->frameCount - 1];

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
                    return NOX_RUNTIME_ERROR;
                }
                PUSH(value);
                break;
            }
            case OP_DEFINE_GLOBAL: {
                ObjString *identifier = READ_STRING();
                noxTableSet(&vm->globals, identifier, PEEK1());
                DROP();
                break;
            }
            case OP_SET_GLOBAL: {
                ObjString *identifier = READ_STRING();
                if (noxTableSet(&vm->globals, identifier, PEEK1())) {
                    noxTableDel(&vm->globals, identifier);
                    runtimeError(vm, "Undefined variable '%s'", identifier->chars);
                    return NOX_RUNTIME_ERROR;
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
                    return NOX_RUNTIME_ERROR;
                }
                Number b = AS_NUMBER(POP());
                Number a = AS_NUMBER(POP());
                PUSH(BOOL_VAL(a > b));
                break;
            }
            case OP_GREATER_EQUAL: {
                if (!IS_NUMBER(PEEK1()) || !IS_NUMBER(PEEK2())) {
                    runtimeError(vm, "Operands must be numbers");
                    return NOX_RUNTIME_ERROR;
                }
                Number b = AS_NUMBER(POP());
                Number a = AS_NUMBER(POP());
                PUSH(BOOL_VAL(a >= b));
                break;
            }
            case OP_LESS: {
                if (!IS_NUMBER(PEEK1()) || !IS_NUMBER(PEEK2())) {
                    runtimeError(vm, "Operands must be numbers");
                    return NOX_RUNTIME_ERROR;
                }
                Number b = AS_NUMBER(POP());
                Number a = AS_NUMBER(POP());
                PUSH(BOOL_VAL(a < b));
                break;
            }
            case OP_LESS_EQUAL: {
                if (!IS_NUMBER(PEEK1()) || !IS_NUMBER(PEEK2())) {
                    runtimeError(vm, "Operands must be numbers");
                    return NOX_RUNTIME_ERROR;
                }
                Number b = AS_NUMBER(POP());
                Number a = AS_NUMBER(POP());
                PUSH(BOOL_VAL(a <= b));
                break;
            }
            case OP_ADD: {
                if (!IS_NUMBER(PEEK1()) || !IS_NUMBER(PEEK2())) {
                    runtimeError(vm, "Operands must be numbers");
                    return NOX_RUNTIME_ERROR;
                }
                Number b = AS_NUMBER(POP());
                Number a = AS_NUMBER(POP());
                PUSH(NUMBER_VAL(a + b));
                break;
            }
            case OP_SUBTRACT: {
                if (!IS_NUMBER(PEEK1()) || !IS_NUMBER(PEEK2())) {
                    runtimeError(vm, "Operands must be numbers");
                    return NOX_RUNTIME_ERROR;
                }
                Number b = AS_NUMBER(POP());
                Number a = AS_NUMBER(POP());
                PUSH(NUMBER_VAL(a - b));
                break;
            }
            case OP_MULTIPLY: {
                if (!IS_NUMBER(PEEK1()) || !IS_NUMBER(PEEK2())) {
                    runtimeError(vm, "Operands must be numbers");
                    return NOX_RUNTIME_ERROR;
                }
                Number b = AS_NUMBER(POP());
                Number a = AS_NUMBER(POP());
                PUSH(NUMBER_VAL(a * b));
                break;
            }
            case OP_DIVIDE: {
                if (!IS_NUMBER(PEEK1()) || !IS_NUMBER(PEEK2())) {
                    runtimeError(vm, "Operands must be numbers");
                    return NOX_RUNTIME_ERROR;
                }
                Number b = AS_NUMBER(POP());
                Number a = AS_NUMBER(POP());
                PUSH(NUMBER_VAL(a / b));
                break;
            }
            case OP_NOT: {
                vm->stackTop[-1] = BOOL_VAL(noxValueFalsey(PEEK1()));
                break;
            }
            case OP_NEGATE: {
                if (!IS_NUMBER(PEEK1())) {
                    runtimeError(vm, "Operand must be a number");
                    return NOX_RUNTIME_ERROR;
                }
                vm->stackTop[-1] = NUMBER_VAL(-AS_NUMBER(PEEK1()));
                break;
            }
            case OP_CONCAT: {
                ObjString *b = noxStringifyValue(vm, PEEK1());
                ObjString *a = noxStringifyValue(vm, PEEK2());

                int length = a->length + b->length;
                char *chars = ALLOCATE_ARRAY(char, length + 1);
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
                if (!IS_STRING(PEEK1())) {
                    runtimeError(vm, "Operand must be a string");
                    return NOX_RUNTIME_ERROR;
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
                    return NOX_RUNTIME_ERROR;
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

                closeUpvalues(vm, frame->slots);

                vm->frameCount--;
                if (vm->frameCount == 0) {
                    DROP();
                    return NOX_OK;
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

    return NOX_OK;
}

/* Interpreter */

NoxResult noxInterpret(VM *vm, const char *identifier, const char *source) {
    return run(vm, noxCompile(vm, identifier, source));
}
