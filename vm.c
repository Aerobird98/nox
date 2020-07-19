#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "common.h"
#include "compiler.h"
#include "debug.h"
#include "memory.h"
#include "object.h"
#include "vm.h"

VM vm;

static void resetStack()
{
    vm.stackTop = vm.stack;
    vm.frameCount = 0;
    // Keep track of open upvalues (the ones that still on the stack)
    vm.upvalues = NULL;
}

static void runtimeError(const char *message, ...)
{
    va_list args;
    va_start(args, message);
    vfprintf(stderr, message, args);
    va_end(args);
    fputs(".\n", stderr);

    for (int i = vm.frameCount - 1; i >= 0; i--)
    {
        CallFrame *frame = &vm.frames[i];
        ObjClosure *closure = frame->closure;

        // -1 because the IP is sitting on the next instruction to be executed.
        size_t instruction = frame->ip - closure->function->chunk.code - 1;

        fprintf(stderr, "line %d in ", closure->function->chunk.lines[instruction]);

        if (closure->function->name == NULL)
        {
            fprintf(stderr, "main\n");
        }
        else
        {
            fprintf(stderr, "%s()\n", closure->function->name->chars);
        }
    }

    resetStack();
}

void initVM()
{
    resetStack();
    vm.objects = NULL;
    initTable(&vm.globals);
    initTable(&vm.strings);
}

void freeVM()
{
    freeTable(&vm.globals);
    freeTable(&vm.strings);
    freeObjects();
}

static Value peek(int distance)
{
    return vm.stackTop[-1 - distance];
}

static bool call(ObjClosure *closure, int argCount)
{
    if (argCount != closure->function->arity)
    {
        runtimeError("Expected %d arguments but got %d", closure->function->arity, argCount);
        return false;
    }

    if (vm.frameCount == FRAMES_MAX)
    {
        runtimeError("Too many callframes in consecutive calls");
        return false;
    }

    CallFrame *frame = &vm.frames[vm.frameCount++];
    frame->closure = closure;
    frame->ip = closure->function->chunk.code;

    frame->slots = vm.stackTop - argCount - 1;
    return true;
}

static bool callValue(Value callee, int argCount)
{
    if (IS_OBJ(callee))
    {
        switch (OBJ_TYPE(callee))
        {
        case OBJ_CLOSURE:
            return call(AS_CLOSURE(callee), argCount);

        default:
            // Non-callable object type.
            break;
        }
    }

    runtimeError("Can only call functions and classes");
    return false;
}

static ObjUpvalue *captureUpvalue(Value *local)
{
    ObjUpvalue *prevUpvalue = NULL;
    ObjUpvalue *upvalue = vm.upvalues;

    while (upvalue != NULL && upvalue->location > local)
    {
        prevUpvalue = upvalue;
        upvalue = upvalue->next;
    }

    if (upvalue != NULL && upvalue->location == local)
        return upvalue;

    ObjUpvalue *createdUpvalue = newUpvalue(local);
    createdUpvalue->next = upvalue;

    if (prevUpvalue == NULL)
    {
        vm.upvalues = createdUpvalue;
    }
    else
    {
        prevUpvalue->next = createdUpvalue;
    }

    return createdUpvalue;
}

static void closeUpvalues(Value *last)
{
    while (vm.upvalues != NULL && vm.upvalues->location >= last)
    {
        ObjUpvalue *upvalue = vm.upvalues;

        upvalue->closed = *upvalue->location;
        upvalue->location = &upvalue->closed;

        vm.upvalues = upvalue->next;
    }
}

static bool isFalsey(Value value)
{
    return IS_NIL(value) || (IS_BOOL(value) && !AS_BOOL(value));
}

static ObjString *concatenate(ObjString *a, ObjString *b)
{
    int length = a->length + b->length;
    char *chars = ALLOCATE(char, length + 1);
    memcpy(chars, a->chars, a->length);
    memcpy(chars + a->length, b->chars, b->length);
    chars[length] = '\0';

    ObjString *result = takeString(chars, length);
    return result;
}

static InterpretResult run(ObjFunction *function)
{
#define PUSH(value) (*vm.stackTop++ = value)
#define POP() (*(--vm.stackTop))
#define BINARY_OP(valueType, op)                        \
    do                                                  \
    {                                                   \
        if (!IS_NUMBER(peek(0)) || !IS_NUMBER(peek(1))) \
        {                                               \
            runtimeError("Operands must be numbers");   \
            return INTERPRET_RUNTIME_ERROR;             \
        }                                               \
        double b = AS_NUMBER(POP());                    \
        double a = AS_NUMBER(POP());                    \
        PUSH(valueType(a op b));                        \
    } while (false)
#define DROP() (vm.stackTop--)
#define DROPN(slots) (vm.stackTop -= slots)
#define READ_BYTE() (*frame->ip++)
#define READ_SHORT() (frame->ip += 2, (uint16_t)((frame->ip[-2] << 8) | frame->ip[-1]))
#define READ_CONSTANT() (frame->closure->function->chunk.constants.values[READ_BYTE()])
#define READ_STRING() AS_STRING(READ_CONSTANT())

    PUSH(OBJ_VAL(function));
    ObjClosure *closure = newClosure(function);
    DROP();
    PUSH(OBJ_VAL(closure));
    callValue(OBJ_VAL(closure), 0);

    CallFrame *frame = &vm.frames[vm.frameCount - 1];

    for (;;)
    {
#ifdef DEBUG_TRACE_EXECUTION
        printf("          ");
        for (Value *slot = vm.stack; slot < vm.stackTop; slot++)
        {
            printf("[ ");
            printValue(*slot);
            printf(" ]");
        }
        printf("\n");

        disassembleInstruction(&frame->closure->function->chunk, (int)(frame->ip - frame->closure->function->chunk.code));
#endif

        uint8_t instruction;
        switch (instruction = READ_BYTE())
        {
        case OP_CONSTANT:
        {
            Value constant = READ_CONSTANT();
            PUSH(constant);
            break;
        }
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
        case OP_POPN:
        {
            uint8_t slots = READ_BYTE();
            DROPN(slots);
            break;
        }
        case OP_GET_LOCAL:
        {
            uint8_t slot = READ_BYTE();
            PUSH(frame->slots[slot]);
            break;
        }
        case OP_SET_LOCAL:
        {
            uint8_t slot = READ_BYTE();
            frame->slots[slot] = peek(0);
            break;
        }
        case OP_GET_UPVALUE:
        {
            uint8_t slot = READ_BYTE();
            PUSH(*frame->closure->upvalues[slot]->location);
            break;
        }
        case OP_SET_UPVALUE:
        {
            uint8_t slot = READ_BYTE();
            *frame->closure->upvalues[slot]->location = peek(0);
            break;
        }
        case OP_CLOSE_UPVALUE:
            closeUpvalues(vm.stackTop - 1);
            DROP();
            break;
        case OP_CLOSE_UPVALUES:
        {
            uint8_t slots = READ_BYTE();
            closeUpvalues(vm.stackTop - slots);
            DROPN(slots);
            break;
        }
        case OP_GET_GLOBAL:
        {
            ObjString *name = READ_STRING();
            Value value;
            if (!tableGet(&vm.globals, name, &value))
            {
                runtimeError("Undefined global variable '%s'", name->chars);
                return INTERPRET_RUNTIME_ERROR;
            }
            PUSH(value);
            break;
        }
        case OP_DEFINE_GLOBAL:
        {
            ObjString *name = READ_STRING();
            tableSet(&vm.globals, name, peek(0));
            DROP();
            break;
        }
        case OP_SET_GLOBAL:
        {
            ObjString *name = READ_STRING();
            if (tableSet(&vm.globals, name, peek(0)))
            {
                tableDelete(&vm.globals, name);
                runtimeError("Undefined global variable '%s'", name->chars);
                return INTERPRET_RUNTIME_ERROR;
            }
            break;
        }
        case OP_EQUAL:
        {
            Value b = POP();
            Value a = POP();
            PUSH(BOOL_VAL(valuesEqual(a, b)));
            break;
        }
        case OP_NOT_EQUAL:
        {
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
        {
            if (IS_STRING(peek(0)) && IS_STRING(peek(1)))
            {
                ObjString *b = AS_STRING(peek(0));
                ObjString *a = AS_STRING(peek(1));
                ObjString *result = concatenate(a, b);
                DROPN(2);
                PUSH(OBJ_VAL(result));
            }
            else if (IS_NUMBER(peek(0)) && IS_NUMBER(peek(1)))
            {
                double b = AS_NUMBER(POP());
                double a = AS_NUMBER(POP());
                PUSH(NUMBER_VAL(a + b));
            }
            else
            {
                runtimeError("Operands must be two numbers or two strings");
                return INTERPRET_RUNTIME_ERROR;
            }
            break;
        }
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
        {
            //PUSH(BOOL_VAL(isFalsey(POP())));
            vm.stackTop[-1] = BOOL_VAL(isFalsey(vm.stackTop[-1]));
            break;
        }
        case OP_NEGATE:
        {
            if (!IS_NUMBER(peek(0)))
            {
                runtimeError("Operand must be a number");
                return INTERPRET_RUNTIME_ERROR;
            }

            //PUSH(NUMBER_VAL(-AS_NUMBER(POP())));
            vm.stackTop[-1] = NUMBER_VAL(-AS_NUMBER(vm.stackTop[-1]));
            break;
        }
        case OP_PRINT:
        {
            printValue(POP());
            printf("\n");
            break;
        }
        case OP_JUMP:
        {
            uint16_t offset = READ_SHORT();
            frame->ip += offset;
            break;
        }
        case OP_AND:
        {
            uint16_t offset = READ_SHORT();
            if (isFalsey(peek(0)))
                frame->ip += offset;

            break;
        }
        case OP_OR:
        {
            uint16_t offset = READ_SHORT();
            if (!isFalsey(peek(0)))
                frame->ip += offset;

            break;
        }
        case OP_LOOP:
        {
            uint16_t offset = READ_SHORT();
            frame->ip -= offset;
            break;
        }
        case OP_CALL:
        {
            int argCount = READ_BYTE();
            if (!callValue(peek(argCount), argCount))
            {
                return INTERPRET_RUNTIME_ERROR;
            }

            frame = &vm.frames[vm.frameCount - 1];
            break;
        }
        case OP_CLOSURE:
        {
            ObjFunction *function = AS_FUNCTION(READ_CONSTANT());
            ObjClosure *closure = newClosure(function);
            PUSH(OBJ_VAL(closure));

            for (int i = 0; i < closure->upvalueCount; i++)
            {
                uint8_t isLocal = READ_BYTE();
                uint8_t index = READ_BYTE();

                if (isLocal)
                {
                    closure->upvalues[i] = captureUpvalue(frame->slots + index);
                }
                else
                {
                    closure->upvalues[i] = frame->closure->upvalues[index];
                }
            }
            break;
        }
        case OP_RETURN:
        {
            Value result = POP();

            closeUpvalues(frame->slots);

            vm.frameCount--;
            if (vm.frameCount == 0)
            {
                DROP();
                return INTERPRET_OK;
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
#undef DROPN
#undef DROP
#undef BINARY_OP
#undef POP
#undef PUSH
}

InterpretResult interpret(const char *source)
{
    ObjFunction *function = compile(source);

    if (function == NULL)
        return INTERPRET_COMPILE_ERROR;

    return run(function);
}