/* The base library: print() and read(). */

#include "vm.h"

static Value printNative(VM *vm, int argCount, Value *args) {
    if (argCount != 1) {
        return NIL_VAL;
    }

    ObjString *string = noxStringifyValue(vm, args[0]);
    printf("%s\n", string->chars);
    return OBJ_VAL(string);
}

static Value readNative(VM *vm, int argCount, Value *args) {
    char buffer[1024];
    if (!fgets(buffer, sizeof(buffer), stdin)) {
        printf("\n");
    }
    return OBJ_VAL(noxCopyString(vm, buffer, (int)strlen(buffer)));
}

void nox_open_base(NoxVM *vm) {
    noxDefineNative(vm, "print", printNative);
    noxDefineNative(vm, "read", readNative);
}
