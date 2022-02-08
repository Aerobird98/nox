#ifndef debug_h
#define debug_h

#include "common.h"
#include "vm.h"

#ifdef DEBUG
    //#define DEBUG_PRINT_CODE
    #define DEBUG_PRINT_STACK
    #define DEBUG_TRACE_EXECUTION
    //#define DEBUG_TRACE_MEMORY
#endif

int disassembleInstruction(VM *vm, Chunk *chunk, int offset);
void disassembleChunk(VM *vm, Chunk *chunk, const char *identifier);
void printStack(VM *vm);

#endif
