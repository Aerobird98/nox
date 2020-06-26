#include <stdio.h>

#include "common.h"
#include "debug.h"
#include "vm.h"

void initVM(VM *vm)
{
}

void freeVM(VM *vm)
{
}

static InterpretResult run(VM *vm, Chunk *chunk)
{
#define READ_BYTE() (*chunk->code++)
#define READ_CONSTANT() (chunk->constants.values[READ_BYTE()])

    for (;;)
    {
#ifdef DEBUG_TRACE_EXECUTION
        disassembleInstruction(chunk, (int)(chunk->code - chunk->code));
#endif
        uint8_t instruction;
        switch (instruction = READ_BYTE())
        {
        case OP_CONSTANT:
        {
            Value constant = READ_CONSTANT();
            printValue(constant);
            printf("\n");
            break;
        }
        case OP_RETURN:
        {
            return INTERPRET_OK;
        }
        }
    }

#undef READ_BYTE
#undef READ_CONSTANT
}

InterpretResult interpret(VM *vm, Chunk *chunk)
{
    return run(vm, chunk);
}