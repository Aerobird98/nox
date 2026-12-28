/* The base library: print(), read(), error() and range(). */

#include <stdio.h>

#include "lib.h"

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

// error(value) or error(value, kind): raises an error. A try's else block
// receives an error with that value and kind ("error" unless given); an
// error it caught earlier is raised again unchanged.
static int errorNative(NoxVM *vm, int argc) {
    if (argc >= 2 && !nox_is_nil(vm, 2)) {
        const char *kind = nox_check_string(vm, 2, NULL);
        if (kind == NULL) {
            return 0;
        }
        nox_set_top(vm, 1);
        // The kind's bytes stay valid: the pop only moved the top.
        return nox_raise_kind(vm, kind);
    }
    nox_set_top(vm, 1);  // Exactly one value: nil when none was given.
    return nox_raise(vm);
}

// read(): a line of standard input with its line end, however long, or an
// empty string after the last one.
static int readNative(NoxVM *vm, int argc) {
    (void)argc;
    TextBuffer line = noxTextStart(vm);
    int next;
    do {
        next = getc(stdin);
        char byte = (char)next;
        noxTextAppend(&line, &byte, next != EOF ? 1 : 0);
    } while (next != EOF && next != '\n' && !line.failed);
    return noxLibPushText(&line);
}

// range(end), range(start, end) or range(start, end, step): the numbers from
// start (0 by default) up to but not including end, step (1 by default) apart.
static int rangeNative(NoxVM *vm, int argc) {
    double start = 0;
    double end;
    double step = 1;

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
            return nox_error_argument(vm, 3, "step must not be zero");
        }
        return 0;
    }
    return 1;
}

void nox_open_base(NoxVM *vm) {
    static const NoxFunction globals[] = {
        {"print", printNative, 0, -1}, {"read", readNative, 0, 0}, {"error", errorNative, 0, 2}, {"range", rangeNative, 1, 3}, {NULL, NULL, 0, 0},
    };
    noxLibGlobals(vm, globals);
}
