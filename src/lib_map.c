/* The map module: the keys and values of maps; also the methods of plain
   maps (`ages->keys()`).

   Uses the inside of the VM (lib.h): it walks and copies entries in
   place and has to tell plain maps from objects, classes and modules. */

#include <limits.h>
#include <math.h>
#include <string.h>

#include "lib.h"

static int collect(NoxVM *vm, bool keys) {
    ObjMap *map = noxLibCheckMap(vm, 1);
    if (map == NULL) {
        return 0;
    }
    nox_new_list(vm);
    ObjList *result = AS_LIST(vm->exec.stackTop[-1]);
    if (!noxLibListRoom(vm, result, map->live)) {
        return 0;
    }
    int position = 0;
    Value key, value;
    while (noxMapNext(map, &position, &key, &value)) {
        noxWriteValueArray(vm, &result->items, keys ? key : value);
    }
    return 1;
}

static int mapKeys(NoxVM *vm, int argc) {
    return collect(vm, true);
}

static int mapValues(NoxVM *vm, int argc) {
    return collect(vm, false);
}

// remove(map, key): removes a key and returns its value (nil if absent).
static int mapRemove(NoxVM *vm, int argc) {
    ObjMap *map = noxLibCheckMap(vm, 1);
    if (map == NULL) {
        return 0;
    }
    Value key = noxLibArgument(vm, 2);
    Value value;
    if (!noxMapGet(map, key, &value)) {
        value = NIL_VAL;
    }
    if (map->kind == MAP_MODULE) {
        return nox_error_kind(vm, "argument", "Bad argument #1 to 'map.remove' (a module cannot be changed)");
    }
    if (map->kind != MAP_PLAIN) {
        return nox_error_kind(vm, "argument", "Bad argument #1 to 'map.remove' (the fields of an object and the functions of a class stay)");
    }
    noxLibPushValue(vm, value);
    noxMapDelete(map, key);
    return 1;
}

// clear(map) takes every key out of a plain map and returns the map.
static int mapClear(NoxVM *vm, int argc) {
    ObjMap *map = noxLibCheckMap(vm, 1);
    if (map == NULL) {
        return 0;
    }
    if (map->kind == MAP_MODULE) {
        return nox_error_kind(vm, "argument", "Bad argument #1 to 'map.clear' (a module cannot be changed)");
    }
    if (map->kind != MAP_PLAIN) {
        return nox_error_kind(vm, "argument", "Bad argument #1 to 'map.clear' (the fields of an object and the functions of a class stay)");
    }
    noxMapClear(vm, map);
    nox_push_value(vm, 1);
    return 1;
}

static int mapCopy(NoxVM *vm, int argc) {
    ObjMap *map = noxLibCheckMap(vm, 1);
    if (map == NULL) {
        return 0;
    }
    // An object stays an object of its class.
    if (map->kind == MAP_OBJECT) {
        noxPush(vm, OBJ_VAL(noxNewEmptyObject(vm, (ObjClass *)map->parent)));
    } else {
        nox_new_map(vm);
    }
    ObjMap *result = AS_MAP(vm->exec.stackTop[-1]);
    int position = 0;
    Value key, value;
    while (noxMapNext(map, &position, &key, &value)) {
        if (result->entryCount == result->entryCapacity && !noxMapRoom(vm, result)) {
            return nox_error_kind(vm, "memory", "Out of memory");
        }
        noxMapAdd(vm, result, key, value);
    }
    return 1;
}

static const NoxFunction mapFunctions[] = {
    {"keys", mapKeys, 1, 1},
    {"values", mapValues, 1, 1},
    {"remove", mapRemove, 2, 2},
    {"copy", mapCopy, 1, 1},
    {"clear", mapClear, 1, 1},
    {NULL, NULL, 0, 0},
};

void nox_open_map(NoxVM *vm) {
    nox_new_library(vm, "map", mapFunctions);
    nox_register_module(vm, "map");
}
