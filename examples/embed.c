/*
 * A minimal example of embedding Nox in a C program.
 *
 * Build: make example && ./build/embed
 */

#include <stdio.h>

#include "nox.h"

int main(void) {
    /* Each VM is independent: globals in one are invisible in the other. */
    NoxVM *a = nox_new();
    NoxVM *b = nox_new();
    if (a == NULL || b == NULL) {
        return 1;
    }

    nox_open_base(a);
    nox_open_base(b);

    nox_eval(a, "a", "var who = \"VM a\";");
    nox_eval(b, "b", "var who = \"VM b\";");

    NoxResult ra = nox_eval(a, "a", "print(\"hello from \" .. who);");
    NoxResult rb = nox_eval(b, "b", "print(\"hello from \" .. who);");

    nox_free(a);
    nox_free(b);

    return ra == NOX_OK && rb == NOX_OK ? 0 : 1;
}
