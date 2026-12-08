#ifndef nox_debug_h
#define nox_debug_h

#include "common.h"
#include "vm.h"

int noxDisassembleInstruction(VM *vm, Chunk *chunk, int offset);
void noxDisassembleChunk(VM *vm, Chunk *chunk, const char *identifier);
// Like noxDisassembleChunk without the title, into [buffer] (cut to fit).
void noxListChunk(VM *vm, Chunk *chunk, char *buffer, size_t size);
void noxPrintStack(VM *vm);

#endif
