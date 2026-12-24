/* clone(value, known): a deep copy, for snapshots of a whole program state
   (a saved game, an undo step). The values of the map [known], if given,
   are not copied but held as they are: what the program has anyway, its
   tables of static data, say (serial writes them by name). */

#include "lib.h"

// The VM stack holds, above the arguments: [seen], a map from each original
// container to its copy, which also keeps the copies from the collector;
// and [work], a list of the originals whose copies are still empty.
enum { CLONE_SEEN = 3,
       CLONE_WORK = 4 };

static ObjMap *seenMap(NoxVM *vm) {
    return AS_MAP(noxLibArgument(vm, CLONE_SEEN));
}

static ObjList *workList(NoxVM *vm) {
    return AS_LIST(noxLibArgument(vm, CLONE_WORK));
}

// Remembers [copy] as the copy of [original], to be filled in later.
static bool remember(NoxVM *vm, Value original, Value copy) {
    ObjMap *seen = seenMap(vm);
    if (seen->entryCount == seen->entryCapacity && !noxMapRoom(vm, seen)) {
        nox_error_kind(vm, "memory", "Out of memory");
        return false;
    }
    noxMapSet(vm, seen, original, copy);
    ObjList *work = workList(vm);
    if (!noxLibListRoom(vm, work, 1)) {
        return false;
    }
    noxWriteValueArray(vm, &work->items, original);
    return true;
}

// Lists, plain maps and objects are copied; an object stays an object of
// its class. What is shared stays shared and a cycle stays a cycle: every
// container is copied once and then stands for itself wherever the
// original was. Strings, numbers and the like are values already; classes,
// modules, functions and fibers are shared, as they are not data. A
// userdata is copied by the `clone` function its type's fields give
// (nox_set_userdata_fields), and shared if there is none.
//
// The copy that stands for [value]: made now, empty, the first time.
// False, with an error raised, when that fails.
static bool copyOf(NoxVM *vm, Value value, Value *result) {
    if (!IS_OBJ(value)) {
        *result = value;
        return true;
    }
    if (noxMapGet(seenMap(vm), value, result)) {
        return true;
    }
    switch (OBJ_TYPE(value)) {
        case OBJ_LIST: {
            ObjList *list = noxNewList(vm);
            noxPush(vm, OBJ_VAL(list));
            bool ok = remember(vm, value, OBJ_VAL(list));
            noxPop(vm);
            *result = OBJ_VAL(list);
            return ok;
        }
        case OBJ_MAP: {
            ObjMap *map = AS_MAP(value);
            if (map->kind == MAP_CLASS || map->kind == MAP_MODULE) {
                *result = value;
                return true;
            }
            ObjMap *copy = map->kind == MAP_OBJECT ? noxNewEmptyObject(vm, (ObjClass *)map->parent) : noxNewMap(vm);
            if (map->kind == MAP_PLAIN && map->parent != NULL) {
                noxPush(vm, OBJ_VAL(copy));
                bool parented = noxMapSetParent(vm, copy, map->parent);
                noxPop(vm);
                if (!parented) {
                    return nox_error_kind(vm, "overflow", "Too many parents"), false;
                }
            }
            noxPush(vm, OBJ_VAL(copy));
            bool ok = remember(vm, value, OBJ_VAL(copy));
            noxPop(vm);
            *result = OBJ_VAL(copy);
            return ok;
        }
        case OBJ_USERDATA: {
            ObjMap *fields = noxUserdataFields(vm, AS_USERDATA(value)->tag);
            Value clone = NIL_VAL;
            if (fields == NULL || !noxMapGet(fields, OBJ_VAL(noxCopyString(vm, "clone", 5)), &clone) || IS_NIL(clone)) {
                *result = value;
                return true;
            }
            noxPush(vm, clone);
            noxPush(vm, value);
            if (nox_call(vm, 1) != NOX_OK) {
                return false;
            }
            Value copy = vm->exec.stackTop[-1];
            // Kept by [seen]; nothing is left to fill in.
            ObjMap *seen = seenMap(vm);
            if (seen->entryCount == seen->entryCapacity && !noxMapRoom(vm, seen)) {
                nox_pop(vm, 1);
                return nox_error_kind(vm, "memory", "Out of memory"), false;
            }
            noxMapSet(vm, seen, value, copy);
            nox_pop(vm, 1);
            *result = copy;
            return true;
        }
        default:
            *result = value;
            return true;
    }
}

// Fills the copy of [original] with copies of what it holds.
static bool fill(NoxVM *vm, Value original) {
    Value copy = NIL_VAL;
    noxMapGet(seenMap(vm), original, &copy);
    if (IS_LIST(original)) {
        // Neither list is held by a C pointer across an allocation: making
        // a copy may move their items.
        for (int i = 0; i < AS_LIST(original)->items.count; i++) {
            Value item;
            if (!copyOf(vm, AS_LIST(original)->items.values[i], &item)) {
                return false;
            }
            ObjList *list = AS_LIST(copy);
            if (!noxLibListRoom(vm, list, 1)) {
                return false;
            }
            noxWriteValueArray(vm, &list->items, item);
        }
        return true;
    }
    int position = 0;
    Value key, value;
    while (noxMapNext(AS_MAP(original), &position, &key, &value)) {
        Value newKey, newValue;
        if (!copyOf(vm, key, &newKey)) {
            return false;
        }
        noxPush(vm, newKey);
        bool ok = copyOf(vm, value, &newValue);
        noxPop(vm);
        if (!ok) {
            return false;
        }
        ObjMap *map = AS_MAP(copy);
        if (map->entryCount == map->entryCapacity && !noxMapRoom(vm, map)) {
            return nox_error_kind(vm, "memory", "Out of memory"), false;
        }
        noxMapAdd(vm, map, newKey, newValue);
    }
    return true;
}

// Has every value of the known argument stand for itself.
static bool keepKnown(NoxVM *vm) {
    Value known = noxLibArgument(vm, 2);
    if (IS_NIL(known)) {
        return true;
    }
    if (!IS_MAP(known)) {
        return nox_error(vm, "Known values must be a map"), false;
    }
    int position = 0;
    Value key, value;
    while (noxMapNext(AS_MAP(known), &position, &key, &value)) {
        ObjMap *seen = seenMap(vm);
        if (IS_OBJ(value)) {
            if (seen->entryCount == seen->entryCapacity && !noxMapRoom(vm, seen)) {
                return nox_error_kind(vm, "memory", "Out of memory"), false;
            }
            noxMapSet(vm, seen, value, value);
        }
    }
    return true;
}

// Uses the inside of the VM (lib.h): the public API has no way to make an
// object of a class without running its `init`, and the copy walks its
// containers in a loop rather than by recursion, so that a long chain of
// them cannot overflow the C stack.
int noxLibClone(NoxVM *vm, int argc) {
    (void)argc;
    nox_set_top(vm, 2);
    nox_new_map(vm);   // CLONE_SEEN
    nox_new_list(vm);  // CLONE_WORK
    if (!keepKnown(vm)) {
        return 0;
    }
    Value result;
    if (!copyOf(vm, noxLibArgument(vm, 1), &result)) {
        return 0;
    }
    noxPush(vm, result);
    while (workList(vm)->items.count > 0) {
        ObjList *work = workList(vm);
        Value original = work->items.values[--work->items.count];
        // Still kept by [seen], as a key.
        if (!fill(vm, original)) {
            return 0;
        }
    }
    return 1;
}
