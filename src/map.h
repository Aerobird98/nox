#ifndef nox_map_h
#define nox_map_h

#include "common.h"
#include "value.h"

typedef struct sObjMap ObjMap;

#define MAP_EMPTY   (-1)
#define MAP_DELETED (-2)

// The same value, bit for bit: enough for every key but numbers (-0 and 0),
// ranges and strings that are not interned.
#if NOX_NAN_BOXING
    #define SAME_VALUE(a, b) ((a) == (b))
#else
    #define SAME_VALUE(a, b) noxValuesEqual(a, b)
#endif

// An entry of a map, in insertion order. A deleted entry has a nil key.
typedef struct sMapEntry {
    Value key;
    Value value;
} MapEntry;

// A map keeps its first few entries inside the object itself, so a small
// record costs a single allocation.
#define MAP_INLINE_ENTRIES 4

void noxInitMapEntries(ObjMap *map);
void noxFreeMapEntries(VM *vm, ObjMap *map);

// Whether a value may be used as a map key (anything but nil and NaN).
bool noxIsValidMapKey(Value key);

bool noxMapGet(ObjMap *map, Value key, Value *value);
// Like noxMapGet, and for an object a function of its class too.
bool noxMapLookup(ObjMap *map, Value key, Value *value);
// Stores a value under a valid key. Storing nil removes the key.
void noxMapSet(VM *vm, ObjMap *map, Value key, Value value);
/* Whether one more entry can be set: false when the map would have to grow
   and there is no memory for that. Code that can raise an error asks before
   noxMapSet; may start a collection. */
bool noxMapRoom(VM *vm, ObjMap *map);
bool noxMapDelete(ObjMap *map, Value key);
// Removes every key and gives back the memory they took.
void noxMapClear(VM *vm, ObjMap *map);
// Makes the empty map [to] hold what [from] holds, each entry in the same
// place, nil values included.
void noxMapCopyEntries(VM *vm, ObjMap *to, ObjMap *from);
// Stores a value, nil too, under a key the map has; false if it has not.
bool noxMapReplace(VM *vm, ObjMap *map, Value key, Value value);
// Like noxMapSet, but nil is a value like any other.
void noxMapPut(VM *vm, ObjMap *map, Value key, Value value);
// Iteration in insertion order: starting at position *position, finds the
// next entry, returns it and moves *position past it. Returns false at the end.
bool noxMapNext(ObjMap *map, int *position, Value *key, Value *value);
// The position of a key's entry, or -1.
int noxMapFindPosition(ObjMap *map, Value key);

#endif
