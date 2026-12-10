/* A hash table keyed by any value but nil and NaN, used by maps. */

#include "map.h"

#include <math.h>

#include "memory.h"
#include "vm.h"
#include "object.h"

#define MAP_MAX_LOAD 0.75

// Maps of up to this many entries have no index: a linear search of a few
// entries beats hashing, and small maps (records, options) are common.
#define MAP_SMALL 8

void noxInitMapEntries(ObjMap *map) {
    map->entries = map->inlineEntries;
    map->entryCount = 0;
    map->entryCapacity = MAP_INLINE_ENTRIES;
    map->live = 0;
    map->scanned = 0;
    map->index = NULL;
    map->indexCapacity = 0;
}

void noxFreeMapEntries(VM *vm, ObjMap *map) {
    if (map->entries != map->inlineEntries) {
        FREE_ARRAY(vm, MapEntry, map->entries, map->entryCapacity);
    }
    FREE_ARRAY(vm, int32_t, map->index, map->indexCapacity);
    noxInitMapEntries(map);
}

bool noxIsValidMapKey(Value key) {
    if (IS_NIL(key)) {
        return false;
    }
    if (IS_NUMBER(key) && isnan(AS_NUMBER(key))) {
        return false;
    }
    return true;
}

static uint32_t hashBits(uint64_t bits) {
    bits ^= bits >> 33;
    bits *= 0xff51afd7ed558ccdULL;
    bits ^= bits >> 33;
    bits *= 0xc4ceb9fe1a85ec53ULL;
    bits ^= bits >> 33;
    return (uint32_t)bits;
}

static uint32_t hashValue(Value key) {
    if (IS_OBJ(key)) {
        if (IS_STRING(key)) {
            return noxStringHash(AS_STRING(key));
        }
        if (IS_RANGE(key)) {
            // By its numbers, as ranges are equal by them; -0 is 0.
            ObjRange *range = AS_RANGE(key);
            double parts[3] = {range->start + 0.0, range->end + 0.0, range->step + 0.0};
            uint64_t hash = 0;
            for (int i = 0; i < 3; i++) {
                uint64_t bits;
                memcpy(&bits, &parts[i], sizeof(bits));
                hash = hash * 31 + hashBits(bits);
            }
            return (uint32_t)hash;
        }
        return hashBits((uint64_t)(uintptr_t)AS_OBJ(key));
    }
    if (IS_NUMBER(key)) {
        Number number = AS_NUMBER(key);
        if (number == 0) {
            // cppcheck-suppress duplicateConditionalAssign
            number = 0;  // -0 and 0 are the same key.
        }
        uint64_t bits;
        memcpy(&bits, &number, sizeof(bits));
        return hashBits(bits);
    }
    if (IS_BOOL(key)) {
        return AS_BOOL(key) ? 3 : 5;
    }
    return 0;
}

// The same value, bit for bit: enough for everything but numbers (-0 and 0)
// and strings that are not interned.
#if NOX_NAN_BOXING
    #define SAME_VALUE(a, b) ((a) == (b))
#else
    #define SAME_VALUE(a, b) noxValuesEqual(a, b)
#endif

// Whether [key] can equal a key with other bits: a number (-0 and 0), a
// string that is not interned or a range. (The short strings among a map's keys all
// are, see noxMapSet; so an interned string is found by its bits.)
static inline bool needsDeepCompare(Value key) {
    return IS_NUMBER(key) || (IS_STRING(key) && !AS_STRING(key)->interned) || IS_RANGE(key);
}

// The index slot for a key: the one holding it, or else the slot where it
// would go (the first deleted slot passed, or the empty slot that ended the
// search).
static int32_t *findSlot(ObjMap *map, Value key) {
    uint32_t mask = (uint32_t)(map->indexCapacity - 1);
    uint32_t i = hashValue(key) & mask;
    int32_t *deleted = NULL;
    bool deep = needsDeepCompare(key);

    for (;;) {
        int32_t *slot = &map->index[i];

        if (*slot == MAP_EMPTY) {
            return deleted != NULL ? deleted : slot;
        }
        if (*slot == MAP_DELETED) {
            if (deleted == NULL) {
                deleted = slot;
            }
        } else if (SAME_VALUE(map->entries[*slot].key, key) || (deep && noxValuesEqual(map->entries[*slot].key, key))) {
            return slot;
        }

        i = (i + 1) & mask;
    }
}

// Drops deleted entries, keeping the order of the others.
static void compact(ObjMap *map) {
    int count = 0;
    for (int i = 0; i < map->entryCount; i++) {
        if (!IS_NIL(map->entries[i].key)) {
            map->entries[count++] = map->entries[i];
        }
    }
    map->entryCount = count;
    map->live = count;
    map->scanned = 0;  // Entries moved: the collector starts this map over.
}

// The position of [key] in a map without an index, or -1.
static inline int linearFind(ObjMap *map, Value key) {
    // Deleted entries have a nil key, which never equals a valid key.
    for (int i = 0; i < map->entryCount; i++) {
        if (SAME_VALUE(map->entries[i].key, key)) {
            return i;
        }
    }

    if (needsDeepCompare(key)) {
        for (int i = 0; i < map->entryCount; i++) {
            if (noxValuesEqual(map->entries[i].key, key)) {
                return i;
            }
        }
    }
    return -1;
}

// Drops deleted entries and rebuilds the index with a new capacity.
static void rebuild(VM *vm, ObjMap *map, int indexCapacity) {
    // Allocate first: a collection here still sees the map as it was.
    int32_t *index = ALLOCATE_ARRAY(vm, int32_t, indexCapacity);
    for (int i = 0; i < indexCapacity; i++) {
        index[i] = MAP_EMPTY;
    }

    compact(map);
    int count = map->entryCount;

    FREE_ARRAY(vm, int32_t, map->index, map->indexCapacity);
    map->index = index;
    map->indexCapacity = indexCapacity;

    for (int i = 0; i < count; i++) {
        *findSlot(map, map->entries[i].key) = i;
    }
}

bool noxMapGet(ObjMap *map, Value key, Value *value) {
    int position = noxMapFindPosition(map, key);
    if (position < 0) {
        return false;
    }

    *value = map->entries[position].value;
    return true;
}

bool noxMapLookup(ObjMap *map, Value key, Value *value) {
    do {
        if (noxMapGet(map, key, value)) {
            return true;
        }
        map = map->parent;
    } while (map != NULL);
    return false;
}

bool noxMapSetParent(VM *vm, ObjMap *map, ObjMap *parent) {
    // The chain through [map] would be what is above it and what is below.
    int length = map->height;
    for (ObjMap *ancestor = parent; ancestor != NULL; ancestor = ancestor->parent) {
        if (ancestor == map || ++length > NOX_MAX_PARENTS) {
            return false;
        }
    }

    map->parent = parent;
    if (parent != NULL) {
        noxBarrierObject(vm, parent);
    }
    // The maps above now have that much below them.
    int height = map->height;
    for (ObjMap *ancestor = parent; ancestor != NULL; ancestor = ancestor->parent) {
        height++;
        if (ancestor->height >= height) {
            break;  // And so do the ones above it already.
        }
        ancestor->height = height;
    }
    return true;
}

bool noxMapRoom(VM *vm, ObjMap *map) {
    // The entries are the bulk of a map; the index grows about when they do.
    if (map->entryCount < map->entryCapacity) {
        return true;
    }
    if (map->entryCapacity > INT32_MAX / 4) {
        return false;
    }

    // What noxMapSet may ask for, at most.
    size_t entries = (size_t)map->entryCapacity * 2 * sizeof(MapEntry);
    size_t index = (size_t)GROW_CAPACITY(map->indexCapacity) * sizeof(int32_t);
    return noxCanAllocate(vm, entries) && noxCanAllocate(vm, index);
}

void noxMapSet(VM *vm, ObjMap *map, Value key, Value value) {
    NOX_ASSERT(map->entryCount <= map->entryCapacity);
    if (IS_NIL(value)) {
        noxMapDelete(map, key);
        return;
    }

    // The map may be one the collector has already looked at.
    noxBarrier(vm, key);
    noxBarrier(vm, value);

    int position = noxMapFindPosition(map, key);
    if (position >= 0) {
        map->entries[position].value = value;
        return;
    }

    // A new key. A short string is interned to be one, which is what lets
    // the names in the source find it by comparing pointers.
    if (IS_STRING(key) && !AS_STRING(key)->interned) {
        key = OBJ_VAL(noxInternString(vm, AS_STRING(key)));
        noxBarrier(vm, key);
    }

    if (map->index == NULL && map->entryCount == MAP_SMALL) {
        if (map->live < MAP_SMALL) {
            compact(map);  // Deleted entries make room; stay small.
        } else {
            rebuild(vm, map, MAP_SMALL * 2);  // Outgrown: switch to an index.
        }
    }

    // Every used entry, deleted or not, holds an index slot until a rebuild.
    if (map->index != NULL && map->entryCount + 1 > map->indexCapacity * MAP_MAX_LOAD) {
        // Grow only when live entries need the room; otherwise rebuilding at
        // the same size just drops the deleted entries.
        int capacity = map->live + 1 > map->indexCapacity * MAP_MAX_LOAD / 2 ? GROW_CAPACITY(map->indexCapacity) : map->indexCapacity;
        rebuild(vm, map, capacity);
    }

    if (map->entryCount == map->entryCapacity) {
        int capacity = map->entryCapacity * 2;
        if (map->entries == map->inlineEntries) {
            // Outgrown the inline entries: move to the heap.
            MapEntry *entries = ALLOCATE_ARRAY(vm, MapEntry, capacity);
            memcpy(entries, map->inlineEntries, sizeof(MapEntry) * (size_t)map->entryCount);
            map->entries = entries;
        } else {
            map->entries = GROW_ARRAY(vm, MapEntry, map->entries, map->entryCapacity, capacity);
        }
        map->entryCapacity = capacity;
    }

    if (map->index != NULL) {
        *findSlot(map, key) = map->entryCount;
    }
    map->entries[map->entryCount].key = key;
    map->entries[map->entryCount].value = value;
    map->entryCount++;
    map->live++;
}

void noxMapClear(VM *vm, ObjMap *map) {
    noxFreeMapEntries(vm, map);
}

bool noxMapDelete(ObjMap *map, Value key) {
    if (map->live == 0 || !noxIsValidMapKey(key)) {
        return false;
    }

    if (map->index == NULL) {
        int position = linearFind(map, key);
        if (position < 0) {
            return false;
        }
        map->entries[position].key = NIL_VAL;
        map->entries[position].value = NIL_VAL;
        map->live--;
        return true;
    }

    int32_t *slot = findSlot(map, key);
    if (*slot < 0) {
        return false;
    }

    map->entries[*slot].key = NIL_VAL;
    map->entries[*slot].value = NIL_VAL;
    *slot = MAP_DELETED;
    map->live--;
    return true;
}

bool noxMapNext(ObjMap *map, int *position, Value *key, Value *value) {
    for (int i = *position; i < map->entryCount; i++) {
        MapEntry *entry = &map->entries[i];
        if (!IS_NIL(entry->key)) {
            *key = entry->key;
            *value = entry->value;
            *position = i + 1;
            return true;
        }
    }

    *position = map->entryCount;
    return false;
}

int noxMapFindPosition(ObjMap *map, Value key) {
    // Objects are always valid keys; only nil and NaN are not.
    if (map->live == 0 || (!IS_OBJ(key) && !noxIsValidMapKey(key))) {
        return -1;
    }

    if (map->index == NULL) {
        return linearFind(map, key);
    }

    int32_t *slot = findSlot(map, key);
    return *slot >= 0 ? *slot : -1;
}

void noxMapCopyEntries(VM *vm, ObjMap *to, ObjMap *from) {
    if (from->entryCount > MAP_INLINE_ENTRIES) {
        to->entries = ALLOCATE_ARRAY(vm, MapEntry, from->entryCapacity);
        to->entryCapacity = from->entryCapacity;
    }
    memcpy(to->entries, from->entries, sizeof(MapEntry) * (size_t)from->entryCount);
    to->entryCount = from->entryCount;
    to->live = from->live;

    if (from->index != NULL) {
        to->index = ALLOCATE_ARRAY(vm, int32_t, from->indexCapacity);
        to->indexCapacity = from->indexCapacity;
        memcpy(to->index, from->index, sizeof(int32_t) * (size_t)from->indexCapacity);
    }
}

bool noxMapReplace(VM *vm, ObjMap *map, Value key, Value value) {
    int position = noxMapFindPosition(map, key);
    if (position < 0) {
        return false;
    }
    noxBarrier(vm, value);
    map->entries[position].value = value;
    return true;
}

void noxMapAdd(VM *vm, ObjMap *map, Value key, Value value) {
    // noxMapSet takes nil for "remove": add something, then make it nil.
    noxMapSet(vm, map, key, IS_NIL(value) ? BOOL_VAL(true) : value);
    if (IS_NIL(value)) {
        map->entries[noxMapFindPosition(map, key)].value = NIL_VAL;
    }
}
