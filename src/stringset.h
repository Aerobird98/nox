#ifndef nox_stringset_h
#define nox_stringset_h

#include "common.h"
#include "value.h"

// The set of interned strings: open addressing over bare pointers, since a
// string carries its own hash. (A map would keep every string alive.)
typedef struct sStringSet {
    int count;       // Live strings.
    int tombstones;  // Entries left behind by removed strings.
    int capacity;
    ObjString **entries;
} StringSet;

void noxInitStringSet(StringSet *set);
void noxFreeStringSet(VM *vm, StringSet *set);
// The interned string with these bytes, or NULL.
ObjString *noxStringSetFind(StringSet *set, const char *chars, int length, uint32_t hash);
// Adds a hashed string that noxStringSetFind did not find. It must be
// reachable: growing the set allocates.
void noxStringSetAdd(VM *vm, StringSet *set, ObjString *string);
void noxStringSetRemove(StringSet *set, ObjString *string);
// Makes a set that has lost most of its strings small again, without
// waiting for the next string to be added (there may be none for long).
// Does nothing when there is no memory for the smaller set.
void noxStringSetShrink(VM *vm, StringSet *set);
// The string in entry [index] of the set, or NULL if there is none.
ObjString *noxStringSetAt(StringSet *set, int index);

#endif
