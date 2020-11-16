#ifndef nox_debug_h
#define nox_debug_h

#include "common.h"
#include "value.h"

#ifdef DEBUG
#define DEBUG_PRINT_CODE
//#define DEBUG_PRINT_STACK
//#define DEBUG_TRACE_EXECUTION
//#define DEBUG_LOG_MEMORY
#endif

void disassembleChunk(Chunk *chunk, const char *identifier);
int disassembleInstruction(Chunk *chunk, int offset);

#endif
