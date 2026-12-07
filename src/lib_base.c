/* The base library: print(), read() and error(), written against the public API. */

#include <stdio.h>
#include <string.h>

#include "nox.h"

// Prints its arguments separated by spaces, then a newline.
static int printNative(NoxVM *vm, int argc) {
    // Everything is turned into text first, so that a `str` function that
    // fails leaves nothing half printed. The texts stay on the stack.
    if (!nox_check_stack(vm, argc + 1)) {
        return nox_error_kind(vm, "overflow", "Too many arguments to print");
    }
    for (int i = 1; i <= argc; i++) {
        if (nox_stringify(vm, i, NULL) == NULL) {
            return 0;
        }
    }
    for (int i = 1; i <= argc; i++) {
        if (i > 1) {
            nox_print(vm, " ");
        }
        // Go through the configured output so embedders can capture it.
        nox_print(vm, nox_to_string(vm, argc + i, NULL));
    }
    nox_print(vm, "\n");

    return 0;
}

// error(value) or error(value, kind): raises an error. A try's else block
// receives an error with that value and kind ("error" unless given); an
// error it caught earlier is raised again unchanged.
static int errorNative(NoxVM *vm, int argc) {
    if (argc >= 2 && !nox_is_nil(vm, 2)) {
        size_t length;
        const char *kind = nox_check_string(vm, 2, &length);
        if (!nox_is_string(vm, 2)) {
            return 0;
        }
        nox_set_top(vm, 1);
        // The kind's bytes stay valid: the pop only moved the top.
        return nox_raise_kind(vm, kind);
    }
    nox_set_top(vm, 1);  // Exactly one value: nil when none was given.
    return nox_raise(vm);
}

static int readNative(NoxVM *vm, int argc) {
    char buffer[1024];
    if (!fgets(buffer, sizeof(buffer), stdin)) {
        buffer[0] = '\0';
    }

    nox_push_string(vm, buffer);
    return 1;
}

// range(end), range(start, end) or range(start, end, step): the numbers from
// start (0 by default) up to but not including end, step (1 by default) apart.
static int rangeNative(NoxVM *vm, int argc) {
    double start = 0;
    double end;
    double step = 1;

    if (argc < 1 || argc > 3) {
        return nox_error_kind(vm, "arity", "Expect 1 to 3 arguments to 'range' but got %d", argc);
    }

    if (argc == 1) {
        end = nox_check_number(vm, 1);
    } else {
        start = nox_check_number(vm, 1);
        end = nox_check_number(vm, 2);
        if (argc == 3) {
            step = nox_check_number(vm, 3);
        }
    }

    if (!nox_new_range(vm, start, end, step)) {
        // A step that is not a number was already reported by the check.
        if (nox_is_number(vm, 3)) {
            return nox_error_kind(vm, "argument", "Bad argument #3 to 'range' (step must not be zero)");
        }
        return 0;
    }
    return 1;
}

void nox_open_base(NoxVM *vm) {
    nox_register(vm, "print", printNative);
    nox_register(vm, "read", readNative);
    nox_register(vm, "error", errorNative);
    nox_register(vm, "range", rangeNative);
}
