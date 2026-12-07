/* The public C API declared in include/nox.h. */

#include "memory.h"
#include "vm.h"

NoxVM *nox_new(void) {
    VM *vm = ALLOCATE(VM);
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
    FREE(VM, vm);
}

NoxResult nox_eval(NoxVM *vm, const char *name, const char *source) {
    return noxInterpret(vm, name, source);
}
