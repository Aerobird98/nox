#ifndef nox_debug_h
#define nox_debug_h

#include "common.h"
#include "vm.h"

// Print an instruction (and return where the next one starts), or a whole
// chunk, with a title.
int noxDisassembleInstruction(VM *vm, Chunk *chunk, int offset);
void noxDisassembleChunk(VM *vm, Chunk *chunk, const char *identifier);
// The chunk as noxDisassembleChunk prints it, without the title: NULL if
// there is no memory for it.
ObjString *noxListChunk(VM *vm, Chunk *chunk);
void noxPrintStack(VM *vm);
// Follows every path through the function's code and checks that each
// instruction finds the values it takes on the stack, that paths that meet
// bring the same number of values, and that none goes past maxSlots, which
// is all the room the VM makes for the function. Returns true if so;
// otherwise writes why to [message].
bool noxVerifyStack(ObjFunction *function, char *message, size_t size);

#endif
