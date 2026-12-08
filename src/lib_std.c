/* The standard library: the functions every script has (type, str, num,
   assert, fiber, done) and what the built-in modules share. Each module
   is a file of its own: lib_math.c, lib_string.c, lib_list.c, lib_map.c
   and lib_gc.c. */

#include <limits.h>
#include <math.h>

#include "lib.h"

// Pushes a map of [functions], named "module.function" for error messages.
// The caller adds anything else and registers it with nox_register_module.
void noxLibNewModule(NoxVM *vm, const char *module, const LibFunction *functions) {
    nox_new_map(vm);
    for (const LibFunction *f = functions; f->name != NULL; f++) {
        char qualified[64];
        snprintf(qualified, sizeof(qualified), "%s.%s", module, f->name);
        nox_push_cfunction(vm, f->function, qualified);
        nox_set_arity(vm, -1, f->min, f->max);
        nox_set_field(vm, -2, f->name);
    }
}

/* Argument helpers */

Value noxLibArgument(NoxVM *vm, int arg) {
    Value *slot = noxApiSlot(vm, arg);
    return slot != NULL ? *slot : NIL_VAL;
}

// Whether there is memory for [bytes] more; raises an error if not. Large
// results are checked like this before they are built (see memory.c).
bool noxLibRoom(NoxVM *vm, size_t bytes) {
    if (noxCanAllocate(vm, bytes)) {
        return true;
    }
    nox_error_kind(vm, "memory", "Out of memory");
    return false;
}

// The same for [extra] more items in a list.
bool noxLibListRoom(NoxVM *vm, ObjList *list, int extra) {
    if (noxValueArrayRoom(vm, &list->items, extra)) {
        return true;
    }
    nox_error_kind(vm, "memory", "Out of memory");
    return false;
}

ObjList *noxLibCheckList(NoxVM *vm, int arg) {
    Value value = noxLibArgument(vm, arg);
    if (!IS_LIST(value)) {
        nox_error_kind(vm, "argument", "Bad argument #%d to '%s' (list expected, got %s)", arg, vm->native->identifier->chars, nox_type_name(nox_type(vm, arg)));
        return NULL;
    }
    return AS_LIST(value);
}

ObjMap *noxLibCheckMap(NoxVM *vm, int arg) {
    Value value = noxLibArgument(vm, arg);
    if (!IS_MAP(value)) {
        nox_error_kind(vm, "argument", "Bad argument #%d to '%s' (map expected, got %s)", arg, vm->native->identifier->chars, nox_type_name(nox_type(vm, arg)));
        return NULL;
    }
    return AS_MAP(value);
}

bool noxLibCheckInteger(NoxVM *vm, int arg, int *result) {
    double number = nox_check_number(vm, arg);
    if (vm->errorState != ERROR_NONE) {
        return false;
    }
    if (number != floor(number) || number < -2147483647.0 || number > 2147483647.0) {
        nox_error_kind(vm, "argument", "Bad argument #%d to '%s' (integer expected)", arg, vm->native->identifier->chars);
        return false;
    }
    *result = (int)number;
    return true;
}

// An optional integer argument: [fallback] when missing or nil.
bool noxLibOptInteger(NoxVM *vm, int arg, int fallback, int *result) {
    if (nox_type(vm, arg) <= NOX_TYPE_NIL) {
        *result = fallback;
        return true;
    }
    return noxLibCheckInteger(vm, arg, result);
}

// Resolves a possibly negative position against [count], clamped to
// [0, count]: the convention of slices.
int noxLibClampPosition(int position, int count) {
    if (position < 0) {
        position += count;
    }
    if (position < 0) {
        return 0;
    }
    return position > count ? count : position;
}

void noxLibPushValue(NoxVM *vm, Value value) {
    noxPush(vm, value);
}

/* Base */

static int typeNative(NoxVM *vm, int argc) {
    // To a script a class and an object are kinds of their own; to the
    // host both are maps (NOX_TYPE_MAP).
    Value value = noxLibArgument(vm, 1);
    if (IS_MAP(value) && AS_MAP(value)->kind != MAP_PLAIN) {
        nox_push_string(vm, AS_MAP(value)->kind == MAP_CLASS ? "class" : AS_MAP(value)->kind == MAP_OBJECT ? "object" : "module");
        return 1;
    }
    nox_push_string(vm, nox_type_name(nox_type(vm, 1) == NOX_TYPE_NONE ? NOX_TYPE_NIL : nox_type(vm, 1)));
    return 1;
}

static int strNative(NoxVM *vm, int argc) {
    nox_stringify(vm, 1, NULL);
    return 1;
}

// num(value): the number a string spells (nil if it is not one), or the
// number itself.
static int numNative(NoxVM *vm, int argc) {
    if (nox_is_number(vm, 1)) {
        nox_push_value(vm, 1);
        return 1;
    }

    size_t length;
    const char *chars = nox_to_string(vm, 1, &length);
    if (chars == NULL || length == 0) {
        nox_push_nil(vm);
        return 1;
    }

    char *end;
    double number = strtod(chars, &end);
    while (*end == ' ' || *end == '\t' || *end == '\n' || *end == '\r') {
        end++;
    }
    if (end != chars + length || chars[0] == ' ' || chars[0] == '\t' || chars[0] == '\n') {
        nox_push_nil(vm);
    } else {
        nox_push_number(vm, number);
    }
    return 1;
}

// assert(condition, message): raises an error when the condition is falsy.
static int assertNative(NoxVM *vm, int argc) {
    if (nox_to_bool(vm, 1)) {
        nox_push_value(vm, 1);
        return 1;
    }
    if (argc >= 2) {
        nox_push_value(vm, 2);
        return nox_raise_kind(vm, "assert");
    }
    return nox_error_kind(vm, "assert", "Assertion failed");
}

// fiber(fn): a fiber that runs [fn], a function taking at most 1 argument.
static int fiberNative(NoxVM *vm, int argc) {
    if (!nox_new_fiber(vm, 1)) {
        return nox_error_kind(vm, "argument", "Bad argument #1 to 'fiber' (function of at most 1 parameter expected)");
    }
    return 1;
}

// done(fiber): whether the fiber has finished.
static int doneNative(NoxVM *vm, int argc) {
    if (!nox_is_fiber(vm, 1)) {
        return nox_error_kind(vm, "argument", "Bad argument #1 to 'done' (fiber expected, got %s)", nox_type_name(nox_type(vm, 1)));
    }
    nox_push_bool(vm, nox_fiber_done(vm, 1));
    return 1;
}

void nox_open_core(NoxVM *vm) {
    nox_open_base(vm);

    static const LibFunction globals[] = {
        {"type", typeNative, 1, 1},     {"str", strNative, 1, 1},     {"num", numNative, 1, 1},
        {"assert", assertNative, 1, 2}, {"fiber", fiberNative, 1, 1}, {"done", doneNative, 1, 1},
        {NULL, NULL, 0, 0},
    };
    for (const LibFunction *f = globals; f->name != NULL; f++) {
        nox_push_cfunction(vm, f->function, f->name);
        nox_set_arity(vm, -1, f->min, f->max);
        nox_set_global(vm, f->name);
        nox_set_constant(vm, f->name);
    }

    // What a fiber answers to with an arrow: `f->done()`.
    static const LibFunction fiberMethods[] = {{"done", doneNative, 1, 1}, {NULL, NULL, 0, 0}};
    nox_new_map(vm);
    for (const LibFunction *f = fiberMethods; f->name != NULL; f++) {
        nox_push_cfunction(vm, f->function, f->name);
        nox_set_arity(vm, -1, f->min, f->max);
        nox_set_field(vm, -2, f->name);
    }
    AS_MAP(vm->stackTop[-1])->kind = MAP_MODULE;
    vm->typeMethods[METHODS_FIBER] = AS_MAP(vm->stackTop[-1]);
    nox_pop(vm, 1);
}

void nox_open_libs(NoxVM *vm) {
    nox_open_core(vm);
    nox_open_math(vm);
    nox_open_string(vm);
    nox_open_list(vm);
    nox_open_map(vm);
    nox_open_gc(vm);
}
