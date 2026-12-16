// A fuzz target for the C API: the input is read as a sequence of API calls
// (push this, append that, collect now, call a script, run a C function that
// makes calls of its own in its window...) on one VM. Next to the VM the
// target keeps a model of the stack window: how many values it holds, the
// type of each, and the value of each nil, boolean, number and string. After
// every call the two must agree, and a few calls have laws of their own:
// appending makes a list one longer, a map gives back what was stored under a
// key, iterating with nox_next visits as many entries as nox_len counts, and
// every userdata is finalized by the time the VM is freed. Any disagreement
// aborts, as does anything the sanitizers report.
//
// The calls keep to the API's rules: no more pushes than nox_check_stack made
// room for, and no pops of values that are not there. Indices are anything,
// in the window or out of it, which the API must take.
//
// With libFuzzer:
//     clang -fsanitize=fuzzer,address,undefined ... fuzz/api.c libnox.a
// Without it, define NOX_FUZZ_STANDALONE for a main() that runs random
// sequences:
//     api-nox [-n COUNT] [-s SEED]
// The standalone program writes each input to api-last.bin before running
// it, so the one that failed is there afterwards; api-nox FILE runs a file.

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nox.h"

#ifdef __cplusplus
extern "C" {
#endif
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);
#ifdef __cplusplus
}
#endif

/* Reading the input */

static const uint8_t *input;
static size_t inputSize;
static size_t inputAt;

static bool more(void) {
    return inputAt < inputSize;
}

static int nextByte(void) {
    return inputAt < inputSize ? input[inputAt++] : 0;
}

static int nextBelow(int n) {
    return n <= 0 ? 0 : nextByte() % n;
}

/* The model of the window */

typedef struct {
    NoxType type;
    bool boolean;
    double number;
    char *chars;  // A copy of a string's bytes.
    size_t length;
} Slot;

#define MAX_SLOTS 96
#define MAX_DEPTH 3

typedef struct {
    Slot slots[MAX_SLOTS];
    int count;
} Model;

static void fail(const char *what, int line) {
    fprintf(stderr, "API fuzz: %s (fuzz/api.c:%d)\n", what, line);
    abort();
}

#define CHECK(condition)                    \
    do {                                    \
        if (!(condition)) {                 \
            fail(#condition, __LINE__);     \
        }                                   \
    } while (0)

static void clearSlot(Slot *slot) {
    free(slot->chars);
    slot->chars = NULL;
    slot->length = 0;
}

// What the VM holds at [index], copied into the model's [slot].
static void readSlot(NoxVM *vm, int index, Slot *slot) {
    clearSlot(slot);
    slot->type = nox_type(vm, index);
    slot->boolean = slot->type == NOX_TYPE_BOOL && nox_to_bool(vm, index);
    slot->number = slot->type == NOX_TYPE_NUMBER ? nox_to_number(vm, index) : 0;
    if (slot->type == NOX_TYPE_STRING) {
        size_t length = 0;
        const char *chars = nox_to_string(vm, index, &length);
        CHECK(chars != NULL);
        slot->chars = (char *)malloc(length + 1);
        CHECK(slot->chars != NULL);
        memcpy(slot->chars, chars, length);
        slot->chars[length] = '\0';
        slot->length = length;
    }
}

// The model takes the value the VM has now on top.
static void modelPushActual(NoxVM *vm, Model *model) {
    CHECK(model->count < MAX_SLOTS);
    Slot *slot = &model->slots[model->count++];
    slot->chars = NULL;
    readSlot(vm, -1, slot);
}

static void modelPop(Model *model, int count) {
    for (int i = 0; i < count; i++) {
        clearSlot(&model->slots[--model->count]);
    }
}

static bool sameNumber(double a, double b) {
    return a == b || (a != a && b != b);
}

// Whether the VM's window is what the model says.
static void verify(NoxVM *vm, const Model *model) {
    CHECK(nox_get_top(vm) == model->count);
    for (int i = 0; i < model->count; i++) {
        const Slot *slot = &model->slots[i];
        int index = i + 1;
        NoxType type = nox_type(vm, index);
        CHECK(type == slot->type);
        // The other views of the value agree with its type.
        CHECK(nox_is_nil(vm, index) == (type == NOX_TYPE_NIL));
        CHECK(nox_is_number(vm, index) == (type == NOX_TYPE_NUMBER));
        CHECK(nox_is_string(vm, index) == (type == NOX_TYPE_STRING));
        CHECK(nox_is_list(vm, index) == (type == NOX_TYPE_LIST));
        CHECK(nox_is_map(vm, index) == (type == NOX_TYPE_MAP));
        CHECK(nox_to_bool(vm, index) == !(type == NOX_TYPE_NIL || (type == NOX_TYPE_BOOL && !slot->boolean)));
        switch (type) {
            case NOX_TYPE_BOOL:
                CHECK(nox_is_bool(vm, index));
                break;
            case NOX_TYPE_NUMBER:
                CHECK(sameNumber(nox_to_number(vm, index), slot->number));
                break;
            case NOX_TYPE_STRING: {
                size_t length = 0;
                const char *chars = nox_to_string(vm, index, &length);
                CHECK(chars != NULL && length == slot->length && memcmp(chars, slot->chars, length) == 0);
                CHECK(nox_len(vm, index) == (int)length);
                break;
            }
            case NOX_TYPE_LIST:
            case NOX_TYPE_MAP:
                CHECK(nox_len(vm, index) >= 0);
                break;
            default:
                CHECK(nox_to_string(vm, index, NULL) == NULL);
                break;
        }
    }
    // Past the window there is nothing.
    CHECK(nox_type(vm, model->count + 1) == NOX_TYPE_NONE);
    CHECK(nox_type(vm, -model->count - 1) == NOX_TYPE_NONE);
    CHECK(nox_type(vm, 0) == NOX_TYPE_NONE);
}

/* Pieces of the calls */

// An index in the window, or now and then one out of it.
static int pickIndex(const Model *model) {
    int byte = nextByte();
    int count = model->count;
    if (byte >= 240 || count == 0) {
        return (byte % 5) - 2 + (byte & 1 ? count + 1 : -count - 1);  // Out, or just past.
    }
    int at = byte % count;
    return byte & 128 ? -(at + 1) : at + 1;
}

// The model's slot for an index the VM has a value at, or NULL.
static Slot *slotAt(Model *model, int index) {
    if (index > 0 && index <= model->count) return &model->slots[index - 1];
    if (index < 0 && -index <= model->count) return &model->slots[model->count + index];
    return NULL;
}

static const char *const names[] = {"a", "b", "key", "", "init", "x y", "\xc3\xa9", "len"};

static const char *pickName(void) {
    return names[nextBelow((int)(sizeof(names) / sizeof(names[0])))];
}

static double pickNumber(void) {
    static const double special[] = {0.0, -0.0, 1.0, -1.0, 0.5, 1e300, -1e-300, 2147483647.0, 4294967296.0, 9007199254740993.0};
    int byte = nextByte();
    if (byte < 128) return (double)(byte % 16);
    if (byte < 200) return special[byte % 10];
    if (byte < 250) {
        double value = 0;
        uint8_t bytes[8];
        for (int i = 0; i < 8; i++) bytes[i] = (uint8_t)nextByte();
        memcpy(&value, bytes, sizeof(value));
        return value;  // Any bits: NaNs of every kind, infinities.
    }
    return byte & 1 ? HUGE_VAL : -HUGE_VAL;
}

// Scripts for nox_eval and nox_load: values of every type, errors, a loop
// that runs into the step limit, and functions that call back into C.
static const char *const scripts[] = {
    "return 1;",
    "return [1, \"two\", [3]];",
    "return [a = 1, b = [2]];",
    "return fun (x) { return x; };",
    "g = [1, 2]; return g;",
    "var g = 1;",
    "return \"s\" .. 1;",
    "error(\"boom\");",
    "error([1], \"kind\");",
    "return fiber(fun () { yield 1; yield [2]; return 3; });",
    "var l = []; for i in range(300) { l->push([i]); } return l;",
    "for { }",
    "return range(5);",
    "return callback(1, \"two\");",
    "return callback(callback, [callback()]);",
    "import gc; gc.collect(); return gc.bytes() > 0;",
    "class P { var x = 1; fun get(self) { return self.x; } } return P();",
    "return nested(fun () { return nested(1); });",
    "return",
    "return 1 + nil;",
};

#define SCRIPT_COUNT ((int)(sizeof(scripts) / sizeof(scripts[0])))

/* Userdata and handles */

static long userdataMade = 0;
static long userdataFinalized = 0;

static void finalize(void *data) {
    CHECK(((uint32_t *)data)[0] == 0x4e6f7821u);  // Still what was written.
    userdataFinalized++;
}

#define MAX_HANDLES 8
static NoxHandle *handles[MAX_HANDLES];
static NoxType handleTypes[MAX_HANDLES];

/* The calls */

static void runCalls(NoxVM *vm, Model *model, int depth, int budget);

// A C function a script can call (as `callback` or `nested`): it runs more
// calls of the input in its own window, which starts with its arguments.
static int nestedFunction(NoxVM *vm, int argc) {
    static int depth = 0;
    if (depth >= MAX_DEPTH || !more()) {
        return 0;
    }
    Model inner;
    inner.count = 0;
    CHECK(nox_get_top(vm) == argc);
    for (int i = 1; i <= argc && inner.count < MAX_SLOTS; i++) {
        Slot *slot = &inner.slots[inner.count++];
        slot->chars = NULL;
        readSlot(vm, i, slot);
    }
    if (inner.count < argc) {
        modelPop(&inner, inner.count);
        return 0;
    }
    depth++;
    runCalls(vm, &inner, depth, 24);
    depth--;
    int results = inner.count > 0 && nextBelow(2) == 0 ? 1 : 0;
    modelPop(&inner, inner.count);
    return results;
}

// A C function with values of its own: pushes the first and the number of
// its arguments back.
static int closureFunction(NoxVM *vm, int argc) {
    nox_push_upvalue(vm, 1);
    nox_push_number(vm, argc);
    if (!nox_set_upvalue(vm, 1)) {
        nox_pop(vm, 1);
    }
    return 1;
}

static void writeOutput(NoxVM *vm, const char *text) {
    (void)vm;
    (void)text;
}

static bool trace = false;

static void writeError(NoxVM *vm, NoxErrorType type, const char *chunk, int line, const char *message) {
    (void)vm;
    (void)chunk;
    if (trace) fprintf(stderr, "    error %d, line %d: %s\n", (int)type, line, message);
}

enum {
    CALL_PUSH_NIL,
    CALL_PUSH_BOOL,
    CALL_PUSH_NUMBER,
    CALL_PUSH_STRING,
    CALL_NEW_LIST,
    CALL_NEW_MAP,
    CALL_NEW_RANGE,
    CALL_PUSH_VALUE,
    CALL_POP,
    CALL_SET_TOP,
    CALL_APPEND,
    CALL_SET_INDEX,
    CALL_GET_INDEX,
    CALL_SET_FIELD,
    CALL_GET_FIELD,
    CALL_INSERT,
    CALL_REMOVE,
    CALL_ITERATE,
    CALL_STRINGIFY,
    CALL_GC,
    CALL_HANDLE,
    CALL_GLOBAL,
    CALL_EVAL,
    CALL_LOAD_AND_CALL,
    CALL_CHECK,
    CALL_CALL,
    CALL_NESTED,
    CALL_CLOSURE,
    CALL_FIBER,
    CALL_PARENT,
    CALL_USERDATA,
    CALL_ERROR,
    CALL_COUNT
};

// NOX_API_TRACE in the environment lists the calls as they are made.

static void runCalls(NoxVM *vm, Model *model, int depth, int budget) {
    while (more() && budget-- > 0) {
        int call = nextBelow(CALL_COUNT);
        // Room for the pushes of any one call.
        if (model->count > MAX_SLOTS - 8) {
            int drop = model->count / 2;
            nox_pop(vm, drop);
            modelPop(model, drop);
        }
        CHECK(nox_check_stack(vm, 8));
        if (trace) fprintf(stderr, "%*scall %d with %d values\n", depth * 2, "", call, model->count);

        switch (call) {
            case CALL_PUSH_NIL:
                nox_push_nil(vm);
                modelPushActual(vm, model);
                CHECK(model->slots[model->count - 1].type == NOX_TYPE_NIL);
                break;
            case CALL_PUSH_BOOL: {
                bool value = nextBelow(2) == 1;
                nox_push_bool(vm, value);
                modelPushActual(vm, model);
                CHECK(model->slots[model->count - 1].boolean == value);
                break;
            }
            case CALL_PUSH_NUMBER: {
                double value = pickNumber();
                nox_push_number(vm, value);
                modelPushActual(vm, model);
                CHECK(sameNumber(model->slots[model->count - 1].number, value));
                break;
            }
            case CALL_PUSH_STRING: {
                char bytes[64];
                int length = nextBelow(64);
                for (int i = 0; i < length; i++) bytes[i] = (char)nextByte();
                if (nextBelow(2) == 0) {
                    nox_push_lstring(vm, bytes, (size_t)length);
                } else {
                    bytes[length] = '\0';
                    nox_push_string(vm, bytes);
                    length = (int)strlen(bytes);
                }
                modelPushActual(vm, model);
                Slot *slot = &model->slots[model->count - 1];
                CHECK(slot->length == (size_t)length && memcmp(slot->chars, bytes, (size_t)length) == 0);
                break;
            }
            case CALL_NEW_LIST:
                nox_new_list(vm);
                modelPushActual(vm, model);
                CHECK(nox_len(vm, -1) == 0);
                break;
            case CALL_NEW_MAP:
                nox_new_map(vm);
                modelPushActual(vm, model);
                CHECK(nox_len(vm, -1) == 0);
                break;
            case CALL_NEW_RANGE: {
                double start = pickNumber(), end = pickNumber(), step = pickNumber();
                bool made = nox_new_range(vm, start, end, step);
                CHECK(made == !(step == 0 || step != step));
                if (made) modelPushActual(vm, model);
                break;
            }
            case CALL_PUSH_VALUE: {
                int index = pickIndex(model);
                Slot *from = slotAt(model, index);
                nox_push_value(vm, index);
                modelPushActual(vm, model);
                Slot *pushed = &model->slots[model->count - 1];
                CHECK(pushed->type == (from != NULL ? from->type : NOX_TYPE_NIL));
                break;
            }
            case CALL_POP: {
                int count = nextBelow(model->count + 1);
                nox_pop(vm, count);
                modelPop(model, count);
                break;
            }
            case CALL_SET_TOP: {
                int top = nextBelow(model->count + 5);
                if (nextBelow(4) == 0) top = -nextBelow(model->count + 1) - 1;  // Relative to the top.
                int newTop = top >= 0 ? top : model->count + top + 1;
                nox_set_top(vm, top);
                if (newTop < model->count) {
                    modelPop(model, model->count - newTop);
                } else {
                    while (model->count < newTop) {
                        Slot *slot = &model->slots[model->count++];
                        slot->chars = NULL;
                        slot->type = NOX_TYPE_NIL;
                        slot->length = 0;
                    }
                }
                break;
            }
            case CALL_APPEND: {
                if (model->count < 1) break;
                int index = pickIndex(model);
                Slot *target = slotAt(model, index);
                int at = index > 0 ? index : model->count + index + 1;  // From the bottom.
                // A list below the value, which stays where it is.
                bool list = target != NULL && target->type == NOX_TYPE_LIST && at < model->count;
                int before = list ? nox_len(vm, at) : -1;
                NoxType type = model->slots[model->count - 1].type;
                bool appended = nox_append(vm, index);
                modelPop(model, 1);
                if (list) {
                    // One longer, with the value at the end.
                    CHECK(appended);
                    CHECK(nox_len(vm, at) == before + 1);
                    nox_push_number(vm, before);
                    CHECK(nox_get_index(vm, at));
                    CHECK(nox_type(vm, -1) == type);
                    nox_pop(vm, 1);
                }
                break;
            }
            case CALL_SET_INDEX: {
                if (model->count < 2) break;
                int index = pickIndex(model);
                Slot *target = slotAt(model, index);
                int at = index > 0 ? index : model->count + index + 1;
                bool map = target != NULL && target->type == NOX_TYPE_MAP && at <= model->count - 2;
                // The key and the value, kept for after nox_set_index pops them.
                Slot key = model->slots[model->count - 2];
                Slot value = model->slots[model->count - 1];
                char keyChars[64];
                bool keyKept = key.type != NOX_TYPE_STRING || key.length <= sizeof(keyChars);
                if (key.type == NOX_TYPE_STRING && keyKept) memcpy(keyChars, key.chars, key.length);
                bool stored = nox_set_index(vm, index);
                modelPop(model, 2);
                if (!map || !stored || !keyKept || value.type == NOX_TYPE_NIL) break;
                // A map gives back what was stored under a key.
                if (key.type == NOX_TYPE_NUMBER) {
                    nox_push_number(vm, key.number);
                } else if (key.type == NOX_TYPE_BOOL) {
                    nox_push_bool(vm, key.boolean);
                } else if (key.type == NOX_TYPE_STRING) {
                    nox_push_lstring(vm, keyChars, key.length);
                } else {
                    break;
                }
                CHECK(nox_get_index(vm, at));
                CHECK(nox_type(vm, -1) == value.type);
                if (value.type == NOX_TYPE_NUMBER) CHECK(sameNumber(nox_to_number(vm, -1), value.number));
                if (value.type == NOX_TYPE_BOOL) CHECK(nox_to_bool(vm, -1) == value.boolean);
                nox_pop(vm, 1);
                break;
            }
            case CALL_GET_INDEX: {
                if (model->count < 1) break;
                int index = pickIndex(model);
                nox_get_index(vm, index);
                modelPop(model, 1);
                modelPushActual(vm, model);
                break;
            }
            case CALL_SET_FIELD: {
                if (model->count < 1) break;
                int index = pickIndex(model);
                nox_set_field(vm, index, pickName());
                modelPop(model, 1);
                break;
            }
            case CALL_GET_FIELD: {
                int index = pickIndex(model);
                NoxType type = nox_get_field(vm, index, pickName());
                modelPushActual(vm, model);
                CHECK(type == model->slots[model->count - 1].type);
                break;
            }
            case CALL_INSERT: {
                if (model->count < 1) break;
                int index = pickIndex(model);
                int position = nextBelow(8) - 2;
                nox_insert(vm, index, position);
                modelPop(model, 1);
                break;
            }
            case CALL_REMOVE: {
                int index = pickIndex(model);
                Slot *target = slotAt(model, index);
                int before = target != NULL && target->type == NOX_TYPE_LIST ? nox_len(vm, index) : -1;
                int position = nextBelow(8) - 2;
                bool removed = nox_remove(vm, index, position);
                if (removed) {
                    modelPushActual(vm, model);
                    if (before >= 0) CHECK(nox_len(vm, index < 0 ? index - 1 : index) == before - 1);
                } else if (nox_get_top(vm) == model->count + 1) {
                    modelPushActual(vm, model);  // A nil in place of the item.
                }
                break;
            }
            case CALL_ITERATE: {
                int index = pickIndex(model);
                Slot *target = slotAt(model, index);
                if (target == NULL || (target->type != NOX_TYPE_LIST && target->type != NOX_TYPE_MAP)) break;
                int at = index > 0 ? index : model->count + index + 1;
                int length = nox_len(vm, at);
                int visited = 0;
                nox_push_nil(vm);
                while (nox_next(vm, at)) {
                    visited++;
                    CHECK(nox_get_top(vm) == model->count + 2);
                    nox_pop(vm, 1);  // The value; the key stays for the next step.
                    CHECK(visited <= length);
                    if (!nox_check_stack(vm, 4)) break;
                }
                CHECK(visited == length);
                CHECK(nox_get_top(vm) == model->count);
                break;
            }
            case CALL_STRINGIFY: {
                int index = pickIndex(model);
                Slot *from = slotAt(model, index);
                size_t length = 0;
                const char *text = nox_stringify(vm, index, &length);
                CHECK(text != NULL && strlen(text) <= length);
                if (from != NULL && from->type == NOX_TYPE_STRING) {
                    CHECK(length == from->length && memcmp(text, from->chars, length) == 0);
                }
                modelPushActual(vm, model);
                break;
            }
            case CALL_GC:
                switch (nextBelow(4)) {
                    case 0: nox_gc_collect(vm); break;
                    case 1: nox_gc_step(vm, nextBelow(64)); break;
                    case 2: nox_gc_stop(vm); break;
                    default: nox_gc_start(vm); break;
                }
                break;
            case CALL_HANDLE: {
                int which = nextBelow(MAX_HANDLES);
                if (handles[which] == NULL) {
                    int index = pickIndex(model);
                    Slot *from = slotAt(model, index);
                    handles[which] = nox_ref(vm, index);
                    handleTypes[which] = from != NULL ? from->type : NOX_TYPE_NIL;
                } else if (nextBelow(2) == 0) {
                    nox_push_ref(vm, handles[which]);
                    modelPushActual(vm, model);
                    CHECK(model->slots[model->count - 1].type == handleTypes[which]);
                } else {
                    nox_unref(vm, handles[which]);
                    handles[which] = NULL;
                }
                break;
            }
            case CALL_GLOBAL: {
                const char *name = pickName();
                if (nextBelow(2) == 0 && model->count > 0) {
                    nox_set_global(vm, name);
                    modelPop(model, 1);
                } else {
                    nox_get_global(vm, name);
                    modelPushActual(vm, model);
                }
                break;
            }
            case CALL_EVAL: {
                const char *script = scripts[nextBelow(SCRIPT_COUNT)];
                if (trace) fprintf(stderr, "%*s  eval %s\n", depth * 2, "", script);
                nox_eval(vm, "fuzz", script);
                if (nextBelow(2) == 0) {
                    nox_get_error(vm);
                    modelPushActual(vm, model);
                }
                break;
            }
            case CALL_LOAD_AND_CALL: {
                const char *script = scripts[nextBelow(SCRIPT_COUNT)];
                if (trace) fprintf(stderr, "%*s  load %s\n", depth * 2, "", script);
                if (nox_load(vm, "fuzz", script) != NOX_OK) {
                    break;  // Nothing pushed.
                }
                modelPushActual(vm, model);
                if (nextBelow(4) == 0) break;  // Called later, or never.
                NoxResult result = nox_call(vm, 0);
                modelPop(model, 1);
                if (result == NOX_OK) modelPushActual(vm, model);
                break;
            }
            case CALL_CHECK: {
                // Compiles and leaves the stack as it was, whatever it finds.
                const char *script = scripts[nextBelow(SCRIPT_COUNT)];
                if (trace) fprintf(stderr, "%*s  check %s\n", depth * 2, "", script);
                nox_check(vm, "fuzz", script);
                break;
            }
            case CALL_CALL: {
                // Whatever is under some arguments, called: functions,
                // fibers, maps, numbers...
                int argc = nextBelow(model->count + 1 < 4 ? model->count + 1 : 4);
                if (model->count < argc + 1) break;
                NoxResult result = nox_call(vm, argc);
                modelPop(model, argc + 1);
                if (result == NOX_OK) modelPushActual(vm, model);
                break;
            }
            case CALL_NESTED: {
                nox_push_cfunction(vm, nestedFunction, "nested");
                if (nextBelow(2) == 0) {
                    nox_set_global(vm, nextBelow(2) == 0 ? "callback" : "nested");
                    break;
                }
                modelPushActual(vm, model);
                int argc = nextBelow(model->count < 4 ? model->count : 4);
                // The function goes under its arguments: copies of values
                // from anywhere in the window.
                for (int i = 0; i < argc; i++) {
                    nox_push_value(vm, pickIndex(model));
                    modelPushActual(vm, model);
                }
                NoxResult result = nox_call(vm, argc);
                modelPop(model, argc + 1);
                if (result == NOX_OK) modelPushActual(vm, model);
                break;
            }
            case CALL_CLOSURE: {
                int count = nextBelow(model->count < 3 ? model->count + 1 : 3);
                if (count == 0) {
                    nox_push_number(vm, 7);
                    modelPushActual(vm, model);
                    count = 1;
                }
                nox_push_cclosure(vm, closureFunction, "closure", count);
                modelPop(model, count);
                modelPushActual(vm, model);
                CHECK(model->slots[model->count - 1].type == NOX_TYPE_FUNCTION);
                if (nextBelow(2) == 0) {
                    // It can only fail where a script runs out of steps.
                    NoxResult result = nox_call(vm, 0);
                    modelPop(model, 1);
                    CHECK(result == NOX_OK || depth > 0);
                    if (result == NOX_OK) modelPushActual(vm, model);
                }
                break;
            }
            case CALL_FIBER: {
                int index = pickIndex(model);
                if (nox_new_fiber(vm, index)) {
                    modelPushActual(vm, model);
                    CHECK(model->slots[model->count - 1].type == NOX_TYPE_FIBER);
                    // Resumed until it ends, a few times at most.
                    for (int i = 0; i < 4 && !nox_fiber_done(vm, -1); i++) {
                        nox_push_value(vm, -1);
                        if (nox_call(vm, 0) == NOX_OK) nox_pop(vm, 1);
                    }
                    CHECK(nox_get_top(vm) == model->count);
                }
                break;
            }
            case CALL_PARENT: {
                int index = pickIndex(model);
                if (nextBelow(2) == 0 && model->count > 0) {
                    nox_set_parent(vm, index);
                    modelPop(model, 1);
                } else {
                    nox_get_parent(vm, index);
                    modelPushActual(vm, model);
                }
                break;
            }
            case CALL_USERDATA: {
                uint32_t *data = (uint32_t *)nox_new_userdata(vm, 4 + (size_t)nextBelow(60), "fuzz", finalize);
                if (data == NULL) break;
                data[0] = 0x4e6f7821u;
                userdataMade++;
                modelPushActual(vm, model);
                CHECK(nox_to_userdata(vm, -1) == data);
                CHECK(nox_test_userdata(vm, -1, "fuzz") == data);
                CHECK(nox_test_userdata(vm, -1, "other") == NULL);
                break;
            }
            case CALL_ERROR:
                // The error of the last failed call, if any, and its fields.
                nox_get_error(vm);
                modelPushActual(vm, model);
                if (model->slots[model->count - 1].type == NOX_TYPE_ERROR) {
                    nox_get_field(vm, -1, "message");
                    modelPushActual(vm, model);
                }
                break;
        }
        verify(vm, model);
    }
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    input = data;
    inputSize = size;
    inputAt = 0;
    userdataMade = 0;
    userdataFinalized = 0;

    NoxConfig config;
    nox_init_config(&config);
    config.write = writeOutput;
    config.error = writeError;
    config.maxHeap = 8 * 1024 * 1024;
    NoxVM *vm = nox_new(&config);
    if (vm == NULL) return 0;
    nox_open_libs(vm);
    nox_set_step_limit(vm, 20000);
    nox_push_cfunction(vm, nestedFunction, "callback");
    nox_set_global(vm, "callback");
    nox_push_cfunction(vm, nestedFunction, "nested");
    nox_set_global(vm, "nested");

    Model model;
    model.count = 0;
    runCalls(vm, &model, 0, 1 << 30);

    for (int i = 0; i < MAX_HANDLES; i++) {
        if (handles[i] != NULL) {
            nox_unref(vm, handles[i]);
            handles[i] = NULL;
        }
    }
    modelPop(&model, model.count);
    nox_free(vm);
    // Every userdata is finalized once, at the latest when the VM goes.
    CHECK(userdataFinalized == userdataMade);
    return 0;
}

#ifdef NOX_FUZZ_STANDALONE

static uint64_t randomState = 0x9e3779b97f4a7c15ULL;

static uint32_t randomNext(void) {
    randomState ^= randomState << 13;
    randomState ^= randomState >> 7;
    randomState ^= randomState << 17;
    return (uint32_t)(randomState >> 16);
}

int main(int argc, char **argv) {
    long count = 10000;
    int first = 1;
    while (first + 1 < argc && argv[first][0] == '-') {
        if (strcmp(argv[first], "-n") == 0) {
            count = strtol(argv[first + 1], NULL, 10);
        } else if (strcmp(argv[first], "-s") == 0) {
            randomState ^= (uint64_t)strtol(argv[first + 1], NULL, 10) * 0x2545f4914f6cdd1dULL;
        } else {
            break;
        }
        first += 2;
    }
    if (freopen("/dev/null", "r", stdin) == NULL) fclose(stdin);
    trace = getenv("NOX_API_TRACE") != NULL;

    if (first < argc) {
        // Run the files given.
        for (int i = first; i < argc; i++) {
            FILE *file = fopen(argv[i], "rb");
            if (file == NULL) {
                fprintf(stderr, "Cannot open %s\n", argv[i]);
                return 74;
            }
            static uint8_t bytes[1 << 16];
            size_t size = fread(bytes, 1, sizeof(bytes), file);
            fclose(file);
            LLVMFuzzerTestOneInput(bytes, size);
        }
        return 0;
    }

    static uint8_t bytes[4096];
    for (long i = 0; i < count; i++) {
        size_t size = 16 + randomNext() % (sizeof(bytes) - 16);
        for (size_t j = 0; j < size; j++) bytes[j] = (uint8_t)randomNext();
        FILE *last = fopen("api-last.bin", "wb");
        if (last != NULL) {
            fwrite(bytes, 1, size, last);
            fclose(last);
        }
        LLVMFuzzerTestOneInput(bytes, size);
    }
    remove("api-last.bin");
    printf("API fuzz: %ld sequences of calls, the VM and the model agreed\n", count);
    return 0;
}

#endif
