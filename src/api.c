/* The public C API declared in include/nox.h. */

#include <math.h>

#include "check.h"
#include "memory.h"
#include "vm.h"

/* Configuration */

static void *defaultReallocate(void *memory, size_t newSize, void *userData) {
    if (newSize == 0) {
        free(memory);
        return NULL;
    }

    return realloc(memory, newSize);
}

static void defaultWrite(NoxVM *vm, const char *text) {
    fputs(text, stdout);
}

int nox_format_error(char *out, size_t size, NoxErrorType type, const char *chunk, int line, const char *message) {
    switch (type) {
        case NOX_ERROR_SYNTAX:
        case NOX_ERROR_WARNING:
            return snprintf(out, size, "line %d in '%s': %s\n", line, chunk, message);
        case NOX_ERROR_RUNTIME:
            // Here [chunk] is the kind of the error; the plain kind that
            // error() gives says nothing worth printing.
            if (chunk != NULL && strcmp(chunk, "error") != 0) {
                return snprintf(out, size, "Error (%s): %s\n", chunk, message);
            }
            return snprintf(out, size, "Error: %s\n", message);
        case NOX_ERROR_TRACE:
            if (line < 0) {
                return snprintf(out, size, "%s\n", message);
            }
            if (line == 0) {
                return snprintf(out, size, "in '%s'\n", chunk);  // A C function has no line.
            }
            if (strcmp(chunk, message) == 0) {
                // Top-level code: the script or module is its own name.
                return snprintf(out, size, "line %d in '%s'\n", line, chunk);
            }
            return snprintf(out, size, "line %d in '%s' of '%s'\n", line, chunk, message);
    }
    if (size > 0) {
        out[0] = '\0';
    }
    return 0;
}

static void defaultError(NoxVM *vm, NoxErrorType type, const char *chunk, int line, const char *message) {
    (void)vm;
    char text[1024];
    nox_format_error(text, sizeof(text), type, chunk, line, message);
    fputs(text, stderr);
}

void nox_init_config(NoxConfig *config) {
    config->reallocate = defaultReallocate;
    config->write = defaultWrite;
    config->error = defaultError;
    config->userData = NULL;
    config->load = NULL;
    config->maxHeap = 0;
    config->fatal = NULL;
}

/* Lifetime */

#if NOX_NAN_BOXING && defined(__ANDROID__) && defined(__aarch64__)
// Android 11 and later tag the pointers malloc returns: their top byte is
// 0xb4, and free() stops the program when the tag is missing. NaN boxing
// keeps only the low 48 bits of a pointer, so every object would lose its
// tag on the way through a Value. Turn the tags off for the process before
// the first allocation; Bionic allows that at any time, and still frees the
// blocks it tagged earlier. mallopt() is weak because Bionic has it only
// from Android 8 (API 26) on, older ones have no tags either.
#ifdef __cplusplus
extern "C" {
#endif
int mallopt(int option, int value) __attribute__((weak));
#ifdef __cplusplus
}
#endif

static void untagHeap(void) {
    const int setHeapTaggingLevel = -204;  // M_BIONIC_SET_HEAP_TAGGING_LEVEL
    const int heapTaggingLevelNone = 0;    // M_HEAP_TAGGING_LEVEL_NONE
    if (mallopt != NULL) {
        mallopt(setHeapTaggingLevel, heapTaggingLevelNone);
    }
}
#else
static void untagHeap(void) {}
#endif

NoxVM *nox_new(const NoxConfig *config) {
    untagHeap();

    NoxConfig defaults;
    nox_init_config(&defaults);

    if (config != NULL) {
        if (config->reallocate != NULL) {
            defaults.reallocate = config->reallocate;
        }
        if (config->write != NULL) {
            defaults.write = config->write;
        }
        if (config->error != NULL) {
            defaults.error = config->error;
        }
        defaults.userData = config->userData;
        defaults.load = config->load;
        defaults.maxHeap = config->maxHeap;
        defaults.fatal = config->fatal;
    }

    // The VM itself comes straight from the allocator: it cannot be counted
    // by the collector that it contains.
    VM *vm = (VM *)defaults.reallocate(NULL, sizeof(VM), defaults.userData);
    if (vm == NULL) {
        return NULL;
    }

    // So does the block kept for running out of memory. Setting the VM up
    // allocates; if that already eats the reserve, there is no VM to have.
    vm->reserve = defaults.reallocate(NULL, NOX_MEMORY_RESERVE, defaults.userData);
    if (vm->reserve == NULL) {
        defaults.reallocate(vm, 0, defaults.userData);
        return NULL;
    }

    noxInitVM(vm, &defaults);
    if (vm->memoryFailed) {
        nox_free(vm);
        return NULL;
    }
    return vm;
}

void nox_free(NoxVM *vm) {
    if (vm == NULL) {
        return;
    }

    NoxConfig config = vm->config;
    noxFreeVM(vm);
    config.reallocate(vm, 0, config.userData);
}

void *nox_get_userdata(NoxVM *vm) {
    return vm->config.userData;
}

void nox_print(NoxVM *vm, const char *text) {
    vm->config.write(vm, text);
}

/* Running code */

NoxResult nox_eval(NoxVM *vm, const char *name, const char *source) {
    return noxInterpret(vm, name, source);
}

NoxResult nox_load(NoxVM *vm, const char *name, const char *source) {
    return noxLoad(vm, name, source);
}

bool nox_check(NoxVM *vm, const char *name, const char *source) {
    return noxCheck(vm, name, source, NULL, NULL);
}

bool nox_check_names(NoxVM *vm, const char *name, const char *source, NoxNameFn fn, void *data) {
    return noxCheck(vm, name, source, fn, data);
}

bool nox_error_span(NoxVM *vm, int *offset, int *length) {
    if (offset != NULL) {
        *offset = vm->errorOffset;
    }
    if (length != NULL) {
        *length = vm->errorOffset >= 0 ? vm->errorLength : 0;
    }
    return vm->errorOffset >= 0;
}

NoxResult nox_call(NoxVM *vm, int argc) {
    if (argc < 0 || nox_get_top(vm) < argc + 1) {
        return NOX_RUNTIME_ERROR;
    }

    return noxCall(vm, argc);
}

NoxType nox_get_error(NoxVM *vm) {
    noxPush(vm, vm->lastError);
    return nox_type(vm, -1);
}

void nox_interrupt(NoxVM *vm) {
    vm->interrupted = 1;
}

void nox_set_step_limit(NoxVM *vm, long steps) {
    vm->stepLimit = steps > 0 ? steps : 0;
    vm->stepsLeft = vm->stepLimit;
}

/* Stack */

// The slot for an API index, or NULL if there is no value there.
Value *noxApiSlot(VM *vm, int index) {
    Value *start = vm->stack + vm->apiStart;
    NOX_ASSERT(vm->stackTop != NULL && vm->stackTop >= start);

    if (index > 0) {
        Value *slot = start + index - 1;
        return slot < vm->stackTop ? slot : NULL;
    }

    if (index < 0) {
        Value *slot = vm->stackTop + index;
        return slot >= start ? slot : NULL;
    }

    return NULL;
}

int nox_get_top(NoxVM *vm) {
    return (int)(vm->stackTop - (vm->stack + vm->apiStart));
}

void nox_set_top(NoxVM *vm, int index) {
    int top = nox_get_top(vm);
    int newTop = index >= 0 ? index : top + index + 1;
    if (newTop < 0) {
        newTop = 0;
    }

    if (newTop > top && !noxEnsureStack(vm, newTop - top)) {
        return;
    }

    while (top < newTop) {
        *vm->stackTop++ = NIL_VAL;
        top++;
    }

    vm->stackTop = vm->stack + vm->apiStart + newTop;
}

void nox_pop(NoxVM *vm, int count) {
    nox_set_top(vm, -count - 1);
}

bool nox_check_stack(NoxVM *vm, int extra) {
    return noxEnsureStack(vm, extra);
}

void nox_push_value(NoxVM *vm, int index) {
    Value *slot = noxApiSlot(vm, index);
    noxPush(vm, slot != NULL ? *slot : NIL_VAL);
}

/* Pushing */

void nox_push_nil(NoxVM *vm) {
    noxPush(vm, NIL_VAL);
}

void nox_push_bool(NoxVM *vm, bool value) {
    noxPush(vm, BOOL_VAL(value));
}

void nox_push_number(NoxVM *vm, double value) {
    if (value != value) {
        // Any NaN from the host becomes the plain one: with NaN boxing an
        // arbitrary NaN payload could pass for another kind of value.
        value = (double)NAN;
    }
    noxPush(vm, NUMBER_VAL(value));
}

void nox_push_string(NoxVM *vm, const char *chars) {
    nox_push_lstring(vm, chars, strlen(chars));
}

void nox_push_lstring(NoxVM *vm, const char *chars, size_t length) {
    noxPush(vm, OBJ_VAL(noxNewString(vm, chars, (int)length)));
}

void nox_push_cfunction(NoxVM *vm, NoxCFunction function, const char *name) {
    nox_push_cclosure(vm, function, name, 0);
}

void nox_push_cclosure(NoxVM *vm, NoxCFunction function, const char *name, int count) {
    // No more values than the caller's part of the stack holds.
    int available = nox_get_top(vm);
    if (count > available) {
        count = available;
    }
    if (count < 0) {
        count = 0;
    }

    ObjString *identifier = noxCopyString(vm, name, (int)strlen(name));
    noxPush(vm, OBJ_VAL(identifier));  // Keep the name alive while allocating.
    ObjNative *native = noxNewNative(vm, function, identifier, count);
    for (int i = 0; i < count; i++) {
        // They leave the stack, so the collector must hear of them here.
        noxBarrier(vm, vm->stackTop[-1 - count + i]);
        native->upvalues[i] = vm->stackTop[-1 - count + i];
    }
    vm->stackTop -= count;
    vm->stackTop[-1] = OBJ_VAL(native);
}

void nox_push_upvalue(NoxVM *vm, int index) {
    ObjNative *native = vm->native;
    noxPush(vm, native != NULL && index >= 1 && index <= native->upvalueCount ? native->upvalues[index - 1] : NIL_VAL);
}

bool nox_set_upvalue(NoxVM *vm, int index) {
    if (nox_get_top(vm) < 1) {
        return false;
    }
    ObjNative *native = vm->native;
    bool ok = native != NULL && index >= 1 && index <= native->upvalueCount;
    if (ok) {
        noxBarrier(vm, vm->stackTop[-1]);
        native->upvalues[index - 1] = vm->stackTop[-1];
    }
    vm->stackTop--;
    return ok;
}

bool nox_set_arity(NoxVM *vm, int index, int min, int max) {
    Value *slot = noxApiSlot(vm, index);
    if (slot == NULL || !IS_NATIVE(*slot)) {
        return false;
    }
    AS_NATIVE(*slot)->minArgs = min < 0 ? 0 : min;
    AS_NATIVE(*slot)->maxArgs = max;
    return true;
}

bool nox_set_userdata_fields(NoxVM *vm, const char *tag) {
    if (nox_get_top(vm) < 1) {
        return false;
    }
    bool ok = tag != NULL && IS_MAP(vm->stackTop[-1]);
    if (ok) {
        noxSetUserdataFields(vm, tag, AS_MAP(vm->stackTop[-1]));
    }
    vm->stackTop--;
    return ok;
}

void nox_set_userdata_access(NoxVM *vm, const char *tag, NoxCFunction get, NoxCFunction set) {
    if (tag != NULL) {
        noxSetUserdataAccess(vm, tag, get, set);
    }
}

void *nox_new_userdata(NoxVM *vm, size_t size, const char *tag, NoxFinalizer finalizer) {
    ObjUserdata *userdata = noxNewUserdata(vm, size, tag, finalizer);
    noxPush(vm, OBJ_VAL(userdata));
    return userdata->data;
}

/* Inspecting */

NoxType nox_type(NoxVM *vm, int index) {
    Value *slot = noxApiSlot(vm, index);
    if (slot == NULL) {
        return NOX_TYPE_NONE;
    }

    Value value = *slot;
    if (IS_NUMBER(value)) {
        return NOX_TYPE_NUMBER;
    }
    if (IS_BOOL(value)) {
        return NOX_TYPE_BOOL;
    }
    if (!IS_OBJ(value)) {
        return NOX_TYPE_NIL;  // nil (or an undefined global's slot).
    }

    switch (OBJ_TYPE(value)) {
        case OBJ_STRING:
            return NOX_TYPE_STRING;
        case OBJ_USERDATA:
            return NOX_TYPE_USERDATA;
        case OBJ_LIST:
            return NOX_TYPE_LIST;
        case OBJ_MAP:
            return NOX_TYPE_MAP;
        case OBJ_FIBER:
            return NOX_TYPE_FIBER;
        case OBJ_RANGE:
            return NOX_TYPE_RANGE;
        case OBJ_ERROR:
            return NOX_TYPE_ERROR;
        default:
            return NOX_TYPE_FUNCTION;
    }
}

const char *nox_type_name(NoxType type) {
    switch (type) {
        case NOX_TYPE_NIL:
            return "nil";
        case NOX_TYPE_BOOL:
            return "bool";
        case NOX_TYPE_NUMBER:
            return "number";
        case NOX_TYPE_STRING:
            return "string";
        case NOX_TYPE_FUNCTION:
            return "function";
        case NOX_TYPE_USERDATA:
            return "userdata";
        case NOX_TYPE_LIST:
            return "list";
        case NOX_TYPE_MAP:
            return "map";
        case NOX_TYPE_FIBER:
            return "fiber";
        case NOX_TYPE_RANGE:
            return "range";
        case NOX_TYPE_ERROR:
            return "error";
        default:
            return "no value";
    }
}

bool nox_is_nil(NoxVM *vm, int index) {
    return nox_type(vm, index) == NOX_TYPE_NIL;
}

bool nox_is_bool(NoxVM *vm, int index) {
    return nox_type(vm, index) == NOX_TYPE_BOOL;
}

bool nox_is_number(NoxVM *vm, int index) {
    return nox_type(vm, index) == NOX_TYPE_NUMBER;
}

bool nox_is_string(NoxVM *vm, int index) {
    return nox_type(vm, index) == NOX_TYPE_STRING;
}

bool nox_is_function(NoxVM *vm, int index) {
    return nox_type(vm, index) == NOX_TYPE_FUNCTION;
}

bool nox_is_userdata(NoxVM *vm, int index) {
    return nox_type(vm, index) == NOX_TYPE_USERDATA;
}

bool nox_is_list(NoxVM *vm, int index) {
    return nox_type(vm, index) == NOX_TYPE_LIST;
}

bool nox_is_map(NoxVM *vm, int index) {
    return nox_type(vm, index) == NOX_TYPE_MAP;
}

bool nox_is_fiber(NoxVM *vm, int index) {
    return nox_type(vm, index) == NOX_TYPE_FIBER;
}

bool nox_is_error(NoxVM *vm, int index) {
    return nox_type(vm, index) == NOX_TYPE_ERROR;
}

/* Reading */

bool nox_to_bool(NoxVM *vm, int index) {
    Value *slot = noxApiSlot(vm, index);
    return slot != NULL && !noxValueFalsey(*slot);
}

double nox_to_number(NoxVM *vm, int index) {
    Value *slot = noxApiSlot(vm, index);
    return slot != NULL && IS_NUMBER(*slot) ? AS_NUMBER(*slot) : 0;
}

const char *nox_to_string(NoxVM *vm, int index, size_t *length) {
    Value *slot = noxApiSlot(vm, index);
    if (slot == NULL || !IS_STRING(*slot)) {
        if (length != NULL) {
            *length = 0;
        }
        return NULL;
    }

    ObjString *string = AS_STRING(*slot);
    if (length != NULL) {
        *length = (size_t)string->length;
    }
    return noxCString(vm, string);
}

void *nox_to_userdata(NoxVM *vm, int index) {
    Value *slot = noxApiSlot(vm, index);
    return slot != NULL && IS_USERDATA(*slot) ? AS_USERDATA(*slot)->data : NULL;
}

const char *nox_stringify(NoxVM *vm, int index, size_t *length) {
    Value *slot = noxApiSlot(vm, index);
    ObjString *string = noxStringifyValue(vm, slot != NULL ? *slot : NIL_VAL);
    if (string == NULL) {
        // No room for the text: an empty string, and an error for the script.
        nox_error_kind(vm, "memory", "Out of memory");
        string = noxCopyString(vm, "", 0);
    }
    noxPush(vm, OBJ_VAL(string));

    if (length != NULL) {
        *length = (size_t)string->length;
    }
    return noxCString(vm, string);
}

/* Lists and maps */

void nox_new_list(NoxVM *vm) {
    ObjList *list = noxNewList(vm);
    noxPush(vm, OBJ_VAL(list));
}

bool nox_new_range(NoxVM *vm, double start, double end, double step) {
    if (step == 0 || step != step) {
        return false;
    }
    // A NaN bound becomes the plain NaN, as in nox_push_number: the range
    // hands its bounds out as numbers, and with NaN boxing an arbitrary NaN
    // payload could pass for another kind of value.
    if (start != start) {
        start = (double)NAN;
    }
    if (end != end) {
        end = (double)NAN;
    }
    ObjRange *range = noxNewRange(vm, start, end, step);
    noxPush(vm, OBJ_VAL(range));
    return true;
}

void nox_new_map(NoxVM *vm) {
    ObjMap *map = noxNewMap(vm);
    noxPush(vm, OBJ_VAL(map));
}

int nox_len(NoxVM *vm, int index) {
    Value *slot = noxApiSlot(vm, index);
    if (slot == NULL) {
        return -1;
    }
    if (IS_STRING(*slot)) {
        return AS_STRING(*slot)->length;
    }
    if (IS_LIST(*slot)) {
        return AS_LIST(*slot)->items.count;
    }
    if (IS_MAP(*slot)) {
        return AS_MAP(*slot)->live;
    }
    if (IS_RANGE(*slot)) {
        return noxRangeCount(AS_RANGE(*slot));
    }
    return -1;
}

bool nox_get_index(NoxVM *vm, int index) {
    // Read the container before touching the stack: a negative index is
    // relative to the top. It stays reachable from its own slot.
    Value *slot = noxApiSlot(vm, index);
    Value container = slot != NULL ? *slot : NIL_VAL;
    if (nox_get_top(vm) < 1) {
        noxPush(vm, NIL_VAL);
        return false;
    }

    Value result;
    // The key stays on the stack while a string index allocates.
    const char *error = noxGetIndex(vm, container, vm->stackTop[-1], &result);
    vm->stackTop[-1] = error == NULL ? result : NIL_VAL;
    return error == NULL;
}

bool nox_set_index(NoxVM *vm, int index) {
    Value *slot = noxApiSlot(vm, index);
    Value container = slot != NULL ? *slot : NIL_VAL;
    if (nox_get_top(vm) < 2) {
        return false;
    }

    // Key and value stay on the stack while the container grows.
    const char *error = noxSetIndex(vm, container, vm->stackTop[-2], vm->stackTop[-1]);
    vm->stackTop -= 2;
    return error == NULL;
}

NoxType nox_get_field(NoxVM *vm, int index, const char *name) {
    Value *slot = noxApiSlot(vm, index);
    Value container = slot != NULL ? *slot : NIL_VAL;

    nox_push_string(vm, name);
    Value result;
    const char *error = noxGetIndex(vm, container, vm->stackTop[-1], &result);
    vm->stackTop[-1] = error == NULL ? result : NIL_VAL;
    return nox_type(vm, -1);
}

bool nox_set_parent(NoxVM *vm, int index) {
    Value *slot = noxApiSlot(vm, index);
    if (nox_get_top(vm) < 1) {
        return false;
    }
    Value parent = vm->stackTop[-1];
    bool ok = slot != NULL && IS_MAP(*slot) && AS_MAP(*slot)->kind == MAP_PLAIN && (IS_NIL(parent) || IS_MAP(parent)) &&
              noxMapSetParent(vm, AS_MAP(*slot), IS_NIL(parent) ? NULL : AS_MAP(parent));
    vm->stackTop--;
    return ok;
}

NoxType nox_get_parent(NoxVM *vm, int index) {
    Value *slot = noxApiSlot(vm, index);
    ObjMap *parent = slot != NULL && IS_MAP(*slot) ? AS_MAP(*slot)->parent : NULL;
    noxPush(vm, parent != NULL ? OBJ_VAL(parent) : NIL_VAL);
    return nox_type(vm, -1);
}

bool nox_set_field(NoxVM *vm, int index, const char *name) {
    Value *slot = noxApiSlot(vm, index);
    Value container = slot != NULL ? *slot : NIL_VAL;
    if (nox_get_top(vm) < 1) {
        return false;
    }

    nox_push_string(vm, name);
    const char *error = noxSetIndex(vm, container, vm->stackTop[-1], vm->stackTop[-2]);
    vm->stackTop -= 2;
    return error == NULL;
}

bool nox_insert(NoxVM *vm, int index, int position) {
    Value *slot = noxApiSlot(vm, index);
    if (nox_get_top(vm) < 1) {
        return false;
    }
    if (slot == NULL || !IS_LIST(*slot)) {
        vm->stackTop--;
        return false;
    }

    ObjList *list = AS_LIST(*slot);
    int count = list->items.count;
    if (position < 0) {
        position += count;
    }
    if (position < 0 || position > count) {
        vm->stackTop--;
        return false;
    }
    if (count == list->items.capacity && !noxValueArrayRoom(vm, &list->items, 1)) {
        nox_error_kind(vm, "memory", "Out of memory");
        vm->stackTop--;
        return false;
    }
    noxWriteValueArray(vm, &list->items, NIL_VAL);  // Make room.
    Value *values = list->items.values;
    memmove(values + position + 1, values + position, sizeof(Value) * (size_t)(count - position));
    noxBarrier(vm, vm->stackTop[-1]);
    values[position] = vm->stackTop[-1];
    noxListReordered(list);
    vm->stackTop--;
    return true;
}

bool nox_remove(NoxVM *vm, int index, int position) {
    Value *slot = noxApiSlot(vm, index);
    ObjList *list = slot != NULL && IS_LIST(*slot) ? AS_LIST(*slot) : NULL;
    int count = list != NULL ? list->items.count : 0;
    if (position < 0) {
        position += count;
    }
    if (list == NULL || position < 0 || position >= count) {
        noxPush(vm, NIL_VAL);
        return false;
    }

    Value *values = list->items.values;
    noxPush(vm, values[position]);
    // Pushing may have moved nothing but the stack; the list is where it was.
    memmove(values + position, values + position + 1, sizeof(Value) * (size_t)(count - position - 1));
    list->items.count--;
    noxListReordered(list);
    return true;
}

bool nox_append(NoxVM *vm, int index) {
    Value *slot = noxApiSlot(vm, index);
    if (nox_get_top(vm) < 1) {
        return false;
    }
    if (slot == NULL || !IS_LIST(*slot)) {
        vm->stackTop--;  // Popped all the same, as nox_insert does.
        return false;
    }

    ObjList *list = AS_LIST(*slot);
    if (list->items.count == list->items.capacity && !noxValueArrayRoom(vm, &list->items, 1)) {
        // No room to grow: an error for the script, if one is running.
        nox_error_kind(vm, "memory", "Out of memory");
        vm->stackTop--;
        return false;
    }
    noxWriteValueArray(vm, &list->items, vm->stackTop[-1]);
    vm->stackTop--;
    return true;
}

bool nox_next(NoxVM *vm, int index) {
    Value *slot = noxApiSlot(vm, index);
    Value container = slot != NULL ? *slot : NIL_VAL;
    if (nox_get_top(vm) < 1) {
        return false;
    }

    Value key = vm->stackTop[-1];
    vm->stackTop--;

    if (IS_LIST(container)) {
        ObjList *list = AS_LIST(container);
        int next = IS_NIL(key) ? 0 : (IS_NUMBER(key) ? (int)AS_NUMBER(key) + 1 : list->items.count);
        if (next < 0 || next >= list->items.count) {
            return false;
        }
        noxPush(vm, NUMBER_VAL(next));
        noxPush(vm, list->items.values[next]);
        return true;
    }

    if (IS_MAP(container)) {
        ObjMap *map = AS_MAP(container);
        int position = 0;
        if (!IS_NIL(key)) {
            position = noxMapFindPosition(map, key);
            if (position < 0) {
                return false;
            }
            position++;
        }

        Value nextKey, nextValue;
        if (!noxMapNext(map, &position, &nextKey, &nextValue)) {
            return false;
        }
        noxPush(vm, nextKey);
        noxPush(vm, nextValue);
        return true;
    }

    return false;
}

/* Errors and argument checks */

static void pendError(VM *vm, const char *kind, const char *format, va_list args) {
    // Keep the first error: later ones are usually consequences of it.
    if (vm->errorState != ERROR_NONE) {
        return;
    }

    vsnprintf(vm->errorMessage, sizeof(vm->errorMessage), format, args);
    snprintf(vm->errorKind, sizeof(vm->errorKind), "%s", kind);

    // The final period is added when the error is reported.
    size_t length = strlen(vm->errorMessage);
    if (length > 0 && vm->errorMessage[length - 1] == '.') {
        vm->errorMessage[length - 1] = '\0';
    }

    vm->errorState = ERROR_PENDING;
}

int nox_error(NoxVM *vm, const char *format, ...) {
    va_list args;
    va_start(args, format);
    pendError(vm, "error", format, args);
    va_end(args);
    return 0;
}

int nox_error_kind(NoxVM *vm, const char *kind, const char *format, ...) {
    va_list args;
    va_start(args, format);
    pendError(vm, kind, format, args);
    va_end(args);
    return 0;
}

int nox_raise_kind(NoxVM *vm, const char *kind) {
    Value value = nox_get_top(vm) > 0 ? vm->stackTop[-1] : NIL_VAL;
    if (vm->errorState == ERROR_NONE) {
        vm->errorValue = value;
        vm->errorHasValue = true;
        snprintf(vm->errorKind, sizeof(vm->errorKind), "%s", kind);
        vm->errorState = ERROR_PENDING;
    }
    if (nox_get_top(vm) > 0) {
        vm->stackTop--;
    }
    return 0;
}

int nox_raise(NoxVM *vm) {
    return nox_raise_kind(vm, "error");
}

int nox_yield(NoxVM *vm) {
    vm->yieldPending = true;
    return 1;
}

const char *noxKindName(VM *vm, int index) {
    Value *slot = noxApiSlot(vm, index);
    if (slot != NULL && IS_MAP(*slot) && AS_MAP(*slot)->kind != MAP_PLAIN) {
        int kind = AS_MAP(*slot)->kind;
        return kind == MAP_CLASS ? "class" : kind == MAP_OBJECT ? "object" : "module";
    }
    return nox_type_name(nox_type(vm, index));
}

static void argumentError(VM *vm, int arg, const char *expected) {
    const char *name = vm->native != NULL ? vm->native->identifier->chars : "?";
    nox_error_kind(vm, "argument", "Bad argument #%d to '%s' (%s expected, got %s)", arg, name, expected, noxKindName(vm, arg));
}

double nox_check_number(NoxVM *vm, int arg) {
    Value *slot = noxApiSlot(vm, arg);
    if (slot == NULL || !IS_NUMBER(*slot)) {
        argumentError(vm, arg, "number");
        return 0;
    }

    return AS_NUMBER(*slot);
}

int nox_check_integer(NoxVM *vm, int arg) {
    Value *slot = noxApiSlot(vm, arg);
    if (slot == NULL || !IS_NUMBER(*slot)) {
        argumentError(vm, arg, "integer");
        return 0;
    }
    double number = AS_NUMBER(*slot);
    if (number != floor(number) || number < -2147483647.0 || number > 2147483647.0) {
        const char *name = vm->native != NULL ? vm->native->identifier->chars : "?";
        nox_error_kind(vm, "argument", "Bad argument #%d to '%s' (integer expected)", arg, name);
        return 0;
    }
    return (int)number;
}

double nox_opt_number(NoxVM *vm, int arg, double fallback) {
    return nox_type(vm, arg) <= NOX_TYPE_NIL ? fallback : nox_check_number(vm, arg);
}

int nox_opt_integer(NoxVM *vm, int arg, int fallback) {
    return nox_type(vm, arg) <= NOX_TYPE_NIL ? fallback : nox_check_integer(vm, arg);
}

bool nox_has_error(NoxVM *vm) {
    return vm->errorState != ERROR_NONE;
}

const char *nox_check_string(NoxVM *vm, int arg, size_t *length) {
    if (!nox_is_string(vm, arg)) {
        argumentError(vm, arg, "string");
        if (length != NULL) {
            *length = 0;
        }
        return "";
    }

    return nox_to_string(vm, arg, length);
}

void *nox_check_userdata(NoxVM *vm, int arg, const char *tag) {
    Value *slot = noxApiSlot(vm, arg);
    if (slot == NULL || !IS_USERDATA(*slot) || AS_USERDATA(*slot)->tag == NULL || strcmp(AS_USERDATA(*slot)->tag, tag) != 0) {
        argumentError(vm, arg, tag);
        return NULL;
    }

    return AS_USERDATA(*slot)->data;
}

void *nox_test_userdata(NoxVM *vm, int index, const char *tag) {
    Value *slot = noxApiSlot(vm, index);
    if (slot == NULL || !IS_USERDATA(*slot) || AS_USERDATA(*slot)->tag == NULL || strcmp(AS_USERDATA(*slot)->tag, tag) != 0) {
        return NULL;
    }

    return AS_USERDATA(*slot)->data;
}

/* Globals */

NoxType nox_get_module(NoxVM *vm, const char *name) {
    ObjString *identifier = noxCopyString(vm, name, (int)strlen(name));
    Value value = NIL_VAL;
    if (!noxTableGet(&vm->modules, identifier, &value)) {
        value = NIL_VAL;
    }
    noxPush(vm, value);
    return nox_type(vm, -1);
}

bool nox_forget_module(NoxVM *vm, const char *name) {
    ObjString *identifier = noxCopyString(vm, name, (int)strlen(name));
    return noxTableDel(&vm->modules, identifier);
}

NoxType nox_get_global(NoxVM *vm, const char *name) {
    ObjString *identifier = noxCopyString(vm, name, (int)strlen(name));

    Value value = NIL_VAL;
    Value slot;
    if (noxTableGet(&vm->globals, identifier, &slot)) {
        value = vm->globalValues.values[(int)AS_NUMBER(slot)];
        if (IS_UNDEFINED(value)) {
            value = NIL_VAL;
        }
    }

    noxPush(vm, value);
    return nox_type(vm, -1);
}

void nox_set_global(NoxVM *vm, const char *name) {
    if (nox_get_top(vm) < 1) {
        return;
    }

    ObjString *identifier = noxCopyString(vm, name, (int)strlen(name));
    int slot = noxGlobalSlot(vm, identifier);
    vm->globalValues.values[slot] = vm->stackTop[-1];
    vm->stackTop--;
}

void nox_set_constant(NoxVM *vm, const char *name) {
    ObjString *identifier = noxCopyString(vm, name, (int)strlen(name));
    int slot = noxGlobalSlot(vm, identifier);
    // No compilation has this number, so no script counts as its owner.
    vm->globalConstants.values[slot] = -1;
}

void nox_register(NoxVM *vm, const char *name, NoxCFunction function) {
    nox_push_cfunction(vm, function, name);
    nox_set_global(vm, name);
}

/* Modules */

void nox_register_module(NoxVM *vm, const char *name) {
    if (nox_get_top(vm) < 1) {
        return;
    }

    ObjString *identifier = noxCopyString(vm, name, (int)strlen(name));
    noxPush(vm, OBJ_VAL(identifier));  // Keep the name alive while the table grows.
    noxTableSet(vm, &vm->modules, identifier, vm->stackTop[-2]);
    // What every script shares, no script may change: from here on the
    // map is closed, to scripts and to the host alike.
    if (IS_MAP(vm->stackTop[-2]) && AS_MAP(vm->stackTop[-2])->kind == MAP_PLAIN) {
        AS_MAP(vm->stackTop[-2])->kind = MAP_MODULE;
    }

    // Four modules also hold the methods of the built-in types.
    static const char *const typeModules[] = {"string", "list", "map", "math"};
    for (int i = 0; i < (int)(sizeof(typeModules) / sizeof(typeModules[0])); i++) {
        if (strcmp(name, typeModules[i]) == 0) {
            vm->typeMethods[i] = IS_MAP(vm->stackTop[-2]) ? AS_MAP(vm->stackTop[-2]) : NULL;
        }
    }
    vm->stackTop -= 2;
}

void nox_new_library(NoxVM *vm, const char *name, const NoxFunction *functions) {
    nox_new_map(vm);
    for (const NoxFunction *f = functions; f->name != NULL; f++) {
        char qualified[64];
        snprintf(qualified, sizeof(qualified), "%s.%s", name, f->name);
        nox_push_cfunction(vm, f->function, qualified);
        nox_set_arity(vm, -1, f->min, f->max);
        nox_set_field(vm, -2, f->name);
    }
}

/* Handles */

NoxHandle *nox_ref(NoxVM *vm, int index) {
    Value *slot = noxApiSlot(vm, index);

    NoxHandle *handle = (NoxHandle *)noxRawReallocate(vm, NULL, sizeof(NoxHandle));
    handle->value = slot != NULL ? *slot : NIL_VAL;
    handle->prev = NULL;
    handle->next = vm->handles;
    if (vm->handles != NULL) {
        vm->handles->prev = handle;
    }
    vm->handles = handle;

    return handle;
}

void nox_push_ref(NoxVM *vm, NoxHandle *handle) {
    noxPush(vm, handle != NULL ? handle->value : NIL_VAL);
}

void nox_unref(NoxVM *vm, NoxHandle *handle) {
    if (handle == NULL) {
        return;
    }

    if (handle->prev != NULL) {
        handle->prev->next = handle->next;
    } else {
        vm->handles = handle->next;
    }
    if (handle->next != NULL) {
        handle->next->prev = handle->prev;
    }

    noxRawReallocate(vm, handle, 0);
}

/* Fibers */

bool nox_new_fiber(NoxVM *vm, int index) {
    Value *slot = noxApiSlot(vm, index);
    if (slot == NULL || !IS_CLOSURE(*slot) || AS_CLOSURE(*slot)->function->arity > 1) {
        return false;
    }
    // The closure stays reachable in its slot while the fiber is made.
    ObjFiber *fiber = noxNewFiber(vm, AS_CLOSURE(*slot));
    noxPush(vm, OBJ_VAL(fiber));
    return true;
}

bool nox_fiber_done(NoxVM *vm, int index) {
    Value *slot = noxApiSlot(vm, index);
    return slot != NULL && IS_FIBER(*slot) && AS_FIBER(*slot)->status == FIBER_DONE;
}

/* Garbage collector */

void nox_gc_collect(NoxVM *vm) {
    noxCollectGarbage(vm);
}

bool nox_gc_step(NoxVM *vm, int kilobytes) {
    size_t bytes = kilobytes > 0 ? (size_t)kilobytes * 1024 : GC_STEP_BYTES;
    return noxCollectStep(vm, bytes / 100 * (size_t)vm->gcStepMultiplier);
}

void nox_gc_stop(NoxVM *vm) {
    vm->gcStopped = true;
}

void nox_gc_start(NoxVM *vm) {
    vm->gcStopped = false;
}

size_t nox_gc_bytes(NoxVM *vm) {
    return vm->bytesAllocated;
}

void nox_gc_tune(NoxVM *vm, int pause, int stepMultiplier) {
    if (pause > 0) {
        vm->gcPause = pause < 100 ? 100 : pause;
    }
    if (stepMultiplier > 0) {
        vm->gcStepMultiplier = stepMultiplier < 100 ? 100 : stepMultiplier;
    }
}
