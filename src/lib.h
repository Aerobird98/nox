#ifndef nox_lib_h
#define nox_lib_h

// What the library modules (lib_*.c) share: the table a module is built
// from and the checks on arguments that the public API has no call for.

#include "memory.h"
#include "vm.h"

typedef struct {
    const char *name;
    NoxCFunction function;
    // How many arguments it takes; a max of -1 is any number.
    int min;
    int max;
} LibFunction;

void noxLibNewModule(NoxVM *vm, const char *module, const LibFunction *functions);
Value noxLibArgument(NoxVM *vm, int arg);
bool noxLibRoom(NoxVM *vm, size_t bytes);
bool noxLibListRoom(NoxVM *vm, ObjList *list, int extra);
ObjList *noxLibCheckList(NoxVM *vm, int arg);
ObjMap *noxLibCheckMap(NoxVM *vm, int arg);
bool noxLibCheckInteger(NoxVM *vm, int arg, int *result);
bool noxLibOptInteger(NoxVM *vm, int arg, int fallback, int *result);
int noxLibClampPosition(int position, int count);
void noxLibPushValue(NoxVM *vm, Value value);

#endif
