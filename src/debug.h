#ifndef nox_debug_h
#define nox_debug_h

#include "common.h"
#include "vm.h"

int noxDisassembleInstruction(VM *vm, Chunk *chunk, int offset);
void noxDisassembleChunk(VM *vm, Chunk *chunk, const char *identifier);
// Like noxDisassembleChunk without the title, into [buffer] (cut to fit).
void noxListChunk(VM *vm, Chunk *chunk, char *buffer, size_t size);
void noxPrintStack(VM *vm);
// Follows every path through the function's code and checks that each
// instruction finds the values it takes on the stack, that paths that meet
// bring the same number of values, and that none goes past maxSlots, which
// is all the room the VM makes for the function. Returns true if so;
// otherwise writes why to [message].
bool noxVerifyStack(ObjFunction *function, char *message, size_t size);

#endif
