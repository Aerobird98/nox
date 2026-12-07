/* The public C API declared in include/nox.h. */

#include "memory.h"
#include "vm.h"

NoxVM *nox_new(void) {
    // The VM itself is allocated directly: the allocator needs a VM to work.
    VM *vm = (VM *)malloc(sizeof(VM));
    if (vm == NULL) {
        return NULL;
    }

    noxInitVM(vm);
    return vm;
}

void nox_free(NoxVM *vm) {
    if (vm == NULL) {
        return;
    }

    noxFreeVM(vm);
    free(vm);
}

NoxResult nox_eval(NoxVM *vm, const char *name, const char *source) {
    return noxInterpret(vm, name, source);
}
