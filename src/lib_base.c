/* The base library: print() and read(), written against the public API. */

#include <stdio.h>
#include <string.h>

#include "nox.h"

static int printNative(NoxVM *vm, int argc) {
    if (argc != 1) {
        return 0;
    }

    const char *text = nox_stringify(vm, 1, NULL);

    // Go through the configured output so embedders can capture it.
    nox_print(vm, text);
    nox_print(vm, "\n");

    return 1;  // The string form of the argument.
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
