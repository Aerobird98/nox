#ifndef debug_h
#define debug_h

#include "common.h"
#include "value.h"

#ifdef DEBUG
#define DEBUG_PRINT_CODE
#define DEBUG_PRINT_STACK
#define DEBUG_TRACE_EXECUTION
#define DEBUG_TRACE_MEMORY
#endif

int disassembleInstruction(Chunk *chunk, int offset);
void disassembleChunk(Chunk *chunk, const char *identifier);

#endif
