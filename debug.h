#ifndef nox_debug_h
#define nox_debug_h

#include "common.h"
#include "value.h"

void disassembleChunk(Chunk *chunk, const char *identifier);
int disassembleInstruction(Chunk *chunk, int offset);

#endif
