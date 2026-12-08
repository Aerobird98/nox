/* The gc module: a say in when the garbage collector works. Written on
   the public API alone, like a module an application adds. */

#include "nox.h"

static int gcCollect(NoxVM *vm, int argc) {
    (void)argc;
    nox_gc_collect(vm);
    return 0;
}

// step(kilobytes) does a slice of collection sized like that much
// allocation; true when a cycle has finished.
static int gcStep(NoxVM *vm, int argc) {
    (void)argc;
    int kilobytes = nox_opt_integer(vm, 1, 0);
    if (nox_has_error(vm)) {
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
    (void)argc;
    int pause = nox_opt_integer(vm, 1, 0);
    int stepMultiplier = nox_opt_integer(vm, 2, 0);
    if (nox_has_error(vm)) {
        return 0;
    }
    nox_gc_tune(vm, pause, stepMultiplier);
    return 0;
}

static const NoxFunction gcFunctions[] = {
    {"collect", gcCollect, 0, 0}, {"step", gcStep, 0, 1}, {"stop", gcStop, 0, 0}, {"start", gcStart, 0, 0}, {"bytes", gcBytes, 0, 0}, {"tune", gcTune, 0, 2}, {NULL, NULL, 0, 0},
};

void nox_open_gc(NoxVM *vm) {
    nox_new_library(vm, "gc", gcFunctions);
    nox_register_module(vm, "gc");
}
