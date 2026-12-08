/* The gc module: a say in when the garbage collector works. */

#include <limits.h>
#include <math.h>
#include <string.h>

#include "lib.h"

static int gcCollect(NoxVM *vm, int argc) {
    (void)argc;
    nox_gc_collect(vm);
    return 0;
}

// step(kilobytes) does a slice of collection sized like that much
// allocation; true when a cycle has finished.
static int gcStep(NoxVM *vm, int argc) {
    int kilobytes = 0;
    if (argc >= 1 && !nox_is_nil(vm, 1) && !noxLibCheckInteger(vm, 1, &kilobytes)) {
        return 0;
    }
    nox_push_bool(vm, nox_gc_step(vm, kilobytes));
    return 1;
}

static int gcStop(NoxVM *vm, int argc) {
    (void)argc;
    nox_gc_stop(vm);
    return 0;
}

static int gcStart(NoxVM *vm, int argc) {
    (void)argc;
    nox_gc_start(vm);
    return 0;
}

static int gcBytes(NoxVM *vm, int argc) {
    (void)argc;
    nox_push_number(vm, (double)nox_gc_bytes(vm));
    return 1;
}

// tune(pause, stepMultiplier): nil or 0 leaves a setting as it is.
static int gcTune(NoxVM *vm, int argc) {
    int settings[2] = {0, 0};
    for (int i = 0; i < 2; i++) {
        if (argc > i && !nox_is_nil(vm, i + 1) && !noxLibCheckInteger(vm, i + 1, &settings[i])) {
            return 0;
        }
    }
    nox_gc_tune(vm, settings[0], settings[1]);
    return 0;
}

static const LibFunction gcFunctions[] = {
    {"collect", gcCollect, 0, 0}, {"step", gcStep, 0, 1}, {"stop", gcStop, 0, 0}, {"start", gcStart, 0, 0}, {"bytes", gcBytes, 0, 0}, {"tune", gcTune, 0, 2}, {NULL, NULL, 0, 0},
};

void nox_open_gc(NoxVM *vm) {
    noxLibNewModule(vm, "gc", gcFunctions);
    nox_register_module(vm, "gc");
}
