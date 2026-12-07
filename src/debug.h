#ifndef nox_debug_h
#define nox_debug_h

#include "common.h"
#include "vm.h"

int noxDisassembleInstruction(VM *vm, Chunk *chunk, int offset);
void noxDisassembleChunk(VM *vm, Chunk *chunk, const char *identifier);
void noxPrintStack(VM *vm);

#endif
