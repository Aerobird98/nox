#include <math.h>
#include <stdio.h>
#include <string.h>

#include "error.h"
#include "memory.h"
#include "number.h"
#include "vm.h"

/* The fields of userdata */

// What the host said about the userdata type [tag]; NULL if nothing.
UserdataType *noxFindUserdataType(VM *vm, const char *tag) {
    if (tag == NULL) {
        return NULL;
    }
    // Usually the very same string literal names the type everywhere.
    for (int i = 0; i < vm->userdataTypeCount; i++) {
        if (vm->userdataTypes[i].tag == tag) {
            return &vm->userdataTypes[i];
        }
    }
    for (int i = 0; i < vm->userdataTypeCount; i++) {
        if (strcmp(vm->userdataTypes[i].tag, tag) == 0) {
            return &vm->userdataTypes[i];
        }
    }
    return NULL;
}

ObjMap *noxUserdataFields(VM *vm, const char *tag) {
    UserdataType *type = noxFindUserdataType(vm, tag);
    return type == NULL ? NULL : type->fields;
}

// The same, adding an empty entry for a new type.
static UserdataType *userdataType(VM *vm, const char *tag) {
    UserdataType *type = noxFindUserdataType(vm, tag);
    if (type != NULL) {
        return type;
    }

    ROOM_FOR_ONE(vm, UserdataType, vm->userdataTypes, vm->userdataTypeCount, vm->userdataTypeCapacity);
    type = &vm->userdataTypes[vm->userdataTypeCount++];
    type->tag = tag;
    type->fields = NULL;
    type->get = NULL;
    type->set = NULL;
    return type;
}

// [fields] must be reachable (on the stack, say): adding the type allocates.
void noxSetUserdataFields(VM *vm, const char *tag, ObjMap *fields) {
    userdataType(vm, tag)->fields = fields;
}

// A native function for a type's get or set, named for error messages.
static ObjNative *accessor(VM *vm, NoxCFunction function, const char *name) {
    ObjString *identifier = noxCopyString(vm, name, (int)strlen(name));
    noxPush(vm, OBJ_VAL(identifier));  // Making the function may collect.
    ObjNative *native = noxNewNative(vm, function, identifier, 0);
    noxPop(vm);
    return native;
}

void noxSetUserdataAccess(VM *vm, const char *tag, NoxCFunction get, NoxCFunction set) {
    // Each function is stored as soon as it exists: the types are roots,
    // and making the next one may collect. The array may move as well.
    userdataType(vm, tag)->get = NULL;
    userdataType(vm, tag)->set = NULL;
    if (get != NULL) {
        ObjNative *native = accessor(vm, get, "get");
        userdataType(vm, tag)->get = native;
    }
    if (set != NULL) {
        ObjNative *native = accessor(vm, set, "set");
        userdataType(vm, tag)->set = native;
    }
}

/* Indexing */

const char noxOutOfMemory[] = "Out of memory";

// Turns an index into a position in [0, count), or [0, count] when allowEnd is
// set (assigning one past the end of a list appends). Negative indexes count
// from the end. -1, and what is wrong in [error], for any other.
static int toPosition(VM *vm, Value key, int count, bool allowEnd, int kind, const char **error) {
    // [kind]: 0 for a list, 1 for a string, 2 for a range.
    static const char *const notInteger[] = {"List index must be an integer", "String index must be an integer", "Range index must be an integer"};
    static const char *const names[] = {"List", "String", "Range"};

    if (!IS_NUMBER(key)) {
        *error = notInteger[kind];
        return -1;
    }

    Number number = AS_NUMBER(key);
    if (number != floor(number)) {
        *error = notInteger[kind];
        return -1;
    }
    Number given = number;
    if (number < 0) {
        number += count;
    }
    if (number < 0 || number > count || (number == count && !allowEnd)) {
        // The message names the index and the length; it is read before
        // anything else can write here.
        char index[32];
        noxFormatDouble(index, sizeof(index), 'g', 14, given);
        snprintf(vm->indexMessage, sizeof(vm->indexMessage), "%s index %s out of bounds (length %d)", names[kind], index, count);
        *error = vm->indexMessage;
        return -1;
    }

    return (int)number;
}

const char *noxGetIndex(VM *vm, Value object, Value key, Value *result) {
    if (IS_LIST(object)) {
        ObjList *list = AS_LIST(object);
        const char *error = NULL;
        int position = toPosition(vm, key, list->items.count, false, 0, &error);
        if (position < 0) {
            return error;
        }
        *result = list->items.values[position];
        return NULL;
    }

    if (IS_MAP(object)) {
        if (!noxMapLookup(AS_MAP(object), key, result)) {
            if (AS_MAP(object)->kind != MAP_PLAIN) {
                return "No such field";
            }
            *result = NIL_VAL;
        }
        return NULL;
    }

    if (IS_STRING(object)) {
        ObjString *string = AS_STRING(object);
        const char *error = NULL;
        int position = toPosition(vm, key, string->length, false, 1, &error);
        if (position < 0) {
            return error;
        }
        *result = OBJ_VAL(noxCopyString(vm, string->chars + position, 1));
        return NULL;
    }

    if (IS_RANGE(object)) {
        // The number a loop over the range would give at that step.
        ObjRange *range = AS_RANGE(object);
        const char *error = NULL;
        int position = toPosition(vm, key, noxRangeCount(range), false, 2, &error);
        if (position < 0) {
            return error;
        }
        *result = NUMBER_VAL(range->start + position * range->step);
        return NULL;
    }

    if (IS_ERROR(object)) {
        *result = IS_STRING(key) ? noxErrorField(vm, AS_ERROR(object), AS_STRING(key)) : NIL_VAL;
        return NULL;
    }

    if (IS_USERDATA(object)) {
        // Only the fields its type shares: this is how the host's C code
        // reads them. A script's read may call the type's get function and
        // is handled by the interpreter (userdataGet).
        UserdataType *type = noxFindUserdataType(vm, AS_USERDATA(object)->tag);
        if (type == NULL || type->fields == NULL) {
            return "This userdata has no fields";
        }
        if (!noxMapLookup(type->fields, key, result)) {
            *result = NIL_VAL;
        }
        return NULL;
    }

    return "Only lists, maps, strings, ranges and errors can be indexed";
}

// Resolves the bound of a slice: nil is [fallback], negative counts from
// the end, and anything outside is clamped to [0, count].
static bool sliceBound(Value bound, int count, int fallback, int *position) {
    if (IS_NIL(bound)) {
        *position = fallback;
        return true;
    }
    if (!IS_NUMBER(bound) || AS_NUMBER(bound) != floor(AS_NUMBER(bound))) {
        return false;
    }
    Number number = AS_NUMBER(bound);
    if (number < 0) {
        number += count;
    }
    *position = number < 0 ? 0 : number > count ? count : (int)number;
    return true;
}

const char *noxSlice(VM *vm, Value object, Value start, Value end, Value *result) {
    if (!IS_LIST(object) && !IS_STRING(object) && !IS_RANGE(object)) {
        return "Only lists, strings and ranges can be sliced";
    }

    int count = IS_LIST(object) ? AS_LIST(object)->items.count : IS_STRING(object) ? AS_STRING(object)->length : noxRangeCount(AS_RANGE(object));
    int from, to;
    if (!sliceBound(start, count, 0, &from) || !sliceBound(end, count, count, &to)) {
        return "Slice bounds must be integers";
    }
    int length = to > from ? to - from : 0;

    if (IS_STRING(object)) {
        if (!noxCanAllocate(vm, (size_t)length + 1)) {
            return noxOutOfMemory;
        }
        *result = OBJ_VAL(noxNewString(vm, AS_STRING(object)->chars + from, length));
        return NULL;
    }

    if (IS_RANGE(object)) {
        // A part of a range is a range: the same steps, fewer of them.
        ObjRange *range = AS_RANGE(object);
        if (!noxCanAllocate(vm, sizeof(ObjRange))) {
            return noxOutOfMemory;
        }
        double first = range->start + from * range->step;
        ObjRange *part = noxNewRange(vm, first, range->start + to * range->step, range->step);
        if (noxRangeCount(part) != length) {
            // A step that is not a whole number may round the end past
            // one step more or less: end halfway into the last step.
            part->end = length == 0 ? first : first + (length - 0.5) * range->step;
        }
        *result = OBJ_VAL(part);
        return NULL;
    }

    ObjList *slice = noxNewList(vm);
    noxPush(vm, OBJ_VAL(slice));  // Growing the list may collect.
    if (!noxValueArrayRoom(vm, &slice->items, length)) {
        noxPop(vm);
        return noxOutOfMemory;
    }
    for (int i = 0; i < length; i++) {
        noxWriteValueArray(vm, &slice->items, AS_LIST(object)->items.values[from + i]);
    }
    noxPop(vm);
    *result = OBJ_VAL(slice);
    return NULL;
}

const char *noxSetIndex(VM *vm, Value object, Value key, Value value) {
    if (IS_LIST(object)) {
        ObjList *list = AS_LIST(object);
        const char *error = NULL;
        int position = toPosition(vm, key, list->items.count, true, 0, &error);
        if (position < 0) {
            return error;
        }
        if (position == list->items.count) {
            if (!noxValueArrayRoom(vm, &list->items, 1)) {
                return noxOutOfMemory;
            }
            noxWriteValueArray(vm, &list->items, value);
        } else {
            noxBarrier(vm, value);
            list->items.values[position] = value;
        }
        return NULL;
    }

    if (IS_MAP(object)) {
        if (IS_NIL(key)) {
            return "Map key cannot be nil";
        }
        if (!noxIsValidMapKey(key)) {
            return "Map key cannot be NaN";
        }
        ObjMap *map = AS_MAP(object);
        if (map->kind == MAP_CLASS) {
            return "A class cannot be changed";
        }
        if (map->kind == MAP_MODULE) {
            return "A module cannot be changed";
        }
        if (map->kind == MAP_OBJECT) {
            // An object has the fields of its class, no more and no fewer.
            return noxMapReplace(vm, map, key, value) ? NULL : "No such field";
        }
        if (map->entryCount == map->entryCapacity && !noxMapRoom(vm, map)) {
            return noxOutOfMemory;
        }
        noxMapSet(vm, map, key, value);
        return NULL;
    }

    return "Only lists and maps support index assignment";
}
