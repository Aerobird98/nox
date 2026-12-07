/* The base library: print() and read(), written against the public API. */

#include <stdio.h>
#include <string.h>

#include "nox.h"

// Prints its arguments separated by spaces, then a newline.
static int printNative(NoxVM *vm, int argc) {
    for (int i = 1; i <= argc; i++) {
        if (i > 1) {
            nox_print(vm, " ");
        }
        // Go through the configured output so embedders can capture it.
        nox_print(vm, nox_stringify(vm, i, NULL));
    }
    nox_print(vm, "\n");

    return 0;
}

static int readNative(NoxVM *vm, int argc) {
    char buffer[1024];
    if (!fgets(buffer, sizeof(buffer), stdin)) {
        buffer[0] = '\0';
    }

    nox_push_string(vm, buffer);
    return 1;
}

void nox_open_base(NoxVM *vm) {
    nox_register(vm, "print", printNative);
    nox_register(vm, "read", readNative);
}
