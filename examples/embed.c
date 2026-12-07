/*
 * A small example of embedding Nox in a C program: a native function, a
 * script callback called from C, and two independent VMs.
 *
 * Build: make example && ./build/embed
 */

#include <stdio.h>

#include "nox.h"

/* clamp(value, min, max): a native function with argument checks. */
static int clamp(NoxVM *vm, int argc) {
    double value = nox_check_number(vm, 1);
    double min = nox_check_number(vm, 2);
    double max = nox_check_number(vm, 3);

    nox_push_number(vm, value < min ? min : value > max ? max
                                                        : value);
    return 1;
}

int main(void) {
    NoxVM *game = nox_new(NULL);
    if (game == NULL) {
        return 1;
    }
    nox_open_base(game);
    nox_register(game, "clamp", clamp);

    /* The script defines an update function that the host calls every frame. */
    NoxResult result = nox_eval(game, "game",
                                "var x = 0;\n"
                                "fun update(dt) {\n"
                                "  x = clamp(x + dt * 40, 0, 100);\n"
                                "  return x;\n"
                                "}\n");
    if (result != NOX_OK) {
        nox_free(game);
        return 1;
    }

    nox_get_global(game, "update");
    NoxHandle *update = nox_ref(game, -1);
    nox_pop(game, 1);

    for (int frame = 1; frame <= 3; frame++) {
        nox_push_ref(game, update);
        nox_push_number(game, 1.0);
        if (nox_call(game, 1) != NOX_OK) {
            break;
        }
        printf("frame %d: x = %g\n", frame, nox_to_number(game, -1));
        nox_pop(game, 1);
    }

    nox_unref(game, update);

    /* A second VM shares nothing with the first. */
    NoxVM *other = nox_new(NULL);
    nox_open_base(other);
    nox_eval(other, "other", "var x = \"separate\"; print(\"other VM: \" .. x);");
    nox_free(other);

    nox_free(game);
    return 0;
}
