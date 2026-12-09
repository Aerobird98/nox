#include "table.h"

#include <string.h>

#include "memory.h"
#include "object.h"

void noxInitTable(Table *table) {
    table->count = 0;
    table->capacity = 0;
    table->fields = NULL;
}

static Field *tableFindField(Field *fields, int capacity, ObjString *key) {
    uint32_t index = noxStringHash(key) & (capacity - 1);
    Field *tombstone = NULL;

    for (;;) {
        Field *field = &fields[index];

        if (field->key == NULL) {
            if (IS_NIL(field->value)) {
                // Empty field.
                return tombstone != NULL ? tombstone : field;
            } else {
                // We found a tombstone.
                if (tombstone == NULL)
                    tombstone = field;
            }
        } else if (noxStringsEqual(field->key, key)) {
            // We found the key.
            return field;
        }

        index = (index + 1) & (capacity - 1);
    }
}

static void tableAdjustCapacity(VM *vm, Table *table, int capacity) {
    // The new fields are one large allocation, more than the reserve may
    // hold. While the table has an empty field left it can do without them:
    // it stays as it is, only fuller, and the next new key tries again.
    bool hasRoom = table->count + 1 < table->capacity;
    size_t size = sizeof(Field) * (size_t)capacity;
    Field *fields = (Field *)(hasRoom ? noxTryReallocate(vm, NULL, 0, size) : noxReallocate(vm, NULL, 0, size));
    if (fields == NULL) {
        return;
    }
    for (int i = 0; i < capacity; i++) {
        fields[i].key = NULL;
        fields[i].value = NIL_VAL;
    }

    table->count = 0;
    for (int i = 0; i < table->capacity; i++) {
        Field *field = &table->fields[i];
        if (field->key == NULL)
            continue;

        Field *dest = tableFindField(fields, capacity, field->key);
        dest->key = field->key;
        dest->value = field->value;
        table->count++;
    }

    FREE_ARRAY(vm, Field, table->fields, table->capacity);
    table->fields = fields;
    table->capacity = capacity;
}

bool noxTableGet(Table *table, ObjString *key, Value *value) {
    if (table->count == 0)
        return false;

    // Find the field.
    Field *field = tableFindField(table->fields, table->capacity, key);
    if (field->key == NULL)
        return false;

    *value = field->value;
    return true;
}

bool noxTableSet(VM *vm, Table *table, ObjString *key, Value value) {
    // count includes tombstones. When it hits the load limit, only grow if
    // the live entries need the room; otherwise rehashing at the same size
    // is enough to clear the tombstones. Without this, a table that sees many
    // deletes (like the interned strings after each collection) grows forever.
    if (table->count + 1 > table->capacity * TABLE_MAX_LOAD) {
        int live = 0;
        for (int i = 0; i < table->capacity; i++) {
            if (table->fields[i].key != NULL) {
                live++;
            }
        }

        int capacity = table->capacity;
        if (live + 1 > capacity * TABLE_MAX_LOAD / 2) {
            capacity = GROW_CAPACITY(capacity);
        }
        tableAdjustCapacity(vm, table, capacity);
    }

    Field *field = tableFindField(table->fields, table->capacity, key);

    bool isNewKey = field->key == NULL;
    if (isNewKey && IS_NIL(field->value))
        table->count++;

    field->key = key;
    field->value = value;
    return isNewKey;
}

bool noxTableDel(Table *table, ObjString *key) {
    if (table->count == 0)
        return false;

    // Find the field.
    Field *field = tableFindField(table->fields, table->capacity, key);
    if (field->key == NULL)
        return false;

    // Place a tombstone in the field.
    field->key = NULL;
    field->value = BOOL_VAL(true);

    return true;
}

// A removed entry: probing goes on past it, and an added string may take it.
#define STRING_TOMBSTONE ((ObjString *)&stringTombstone)
static const char stringTombstone = 0;

void noxInitStringSet(StringSet *set) {
    set->count = 0;
    set->tombstones = 0;
    set->capacity = 0;
    set->entries = NULL;
}

void noxFreeStringSet(VM *vm, StringSet *set) {
    FREE_ARRAY(vm, ObjString *, set->entries, set->capacity);
    noxInitStringSet(set);
}

ObjString *noxStringSetFind(StringSet *set, const char *chars, int length, uint32_t hash) {
    if (set->count == 0)
        return NULL;

    uint32_t mask = (uint32_t)set->capacity - 1;
    uint32_t index = hash & mask;

    for (;;) {
        ObjString *entry = set->entries[index];

        if (entry == NULL) {
            return NULL;
        }
        if (entry != STRING_TOMBSTONE && entry->hash == hash && entry->length == length &&
            memcmp(entry->chars, chars, (size_t)length) == 0) {
            return entry;
        }

        index = (index + 1) & mask;
    }
}

// Moves the set into [capacity] entries, leaving the tombstones behind.
static void stringSetResize(VM *vm, StringSet *set, int capacity) {
    // The new entries are one large allocation, more than the reserve may
    // hold. While the set has an empty entry left it can do without them:
    // it stays as it is, only fuller, and the next string tries again.
    // (Allocating may collect, and so remove strings from the entries about
    // to be copied; they are read only after it.)
    bool hasRoom = set->count + set->tombstones + 1 < set->capacity;
    size_t size = sizeof(ObjString *) * (size_t)capacity;
    ObjString **entries = (ObjString **)(hasRoom ? noxTryReallocate(vm, NULL, 0, size) : noxReallocate(vm, NULL, 0, size));
    if (entries == NULL) {
        return;
    }
    for (int i = 0; i < capacity; i++) {
        entries[i] = NULL;
    }

    uint32_t mask = (uint32_t)capacity - 1;
    for (int i = 0; i < set->capacity; i++) {
        ObjString *entry = set->entries[i];
        if (entry == NULL || entry == STRING_TOMBSTONE)
            continue;

        uint32_t index = entry->hash & mask;
        while (entries[index] != NULL) {
            index = (index + 1) & mask;
        }
        entries[index] = entry;
    }

    FREE_ARRAY(vm, ObjString *, set->entries, set->capacity);
    set->entries = entries;
    set->capacity = capacity;
    set->tombstones = 0;
}

void noxStringSetAdd(VM *vm, StringSet *set, ObjString *string) {
    // Tombstones fill the set like strings do. When it is full of them (the
    // collector removes many strings at once), rehashing clears them; the
    // set grows only if the live strings need the room, and shrinks when
    // they fill less than an eighth of what a set their size may.
    if (set->count + set->tombstones + 1 > set->capacity * TABLE_MAX_LOAD) {
        int capacity = set->capacity;
        if (set->count + 1 > capacity * TABLE_MAX_LOAD / 2) {
            capacity = GROW_CAPACITY(capacity);
        } else {
            // Mostly tombstones: give back what a burst of temporary
            // strings made the set grow to.
            while (capacity > ARRAY_MAX_CAPACITY && set->count + 1 <= capacity * TABLE_MAX_LOAD / 8) {
                capacity /= 2;
            }
        }
        stringSetResize(vm, set, capacity);
    }

    uint32_t mask = (uint32_t)set->capacity - 1;
    uint32_t index = string->hash & mask;
    while (set->entries[index] != NULL && set->entries[index] != STRING_TOMBSTONE) {
        index = (index + 1) & mask;
    }
    if (set->entries[index] != NULL) {
        set->tombstones--;
    }
    set->entries[index] = string;
    set->count++;
}

ObjString *noxStringSetAt(StringSet *set, int index) {
    ObjString *entry = set->entries[index];
    return entry == STRING_TOMBSTONE ? NULL : entry;
}

void noxStringSetRemove(StringSet *set, ObjString *string) {
    if (set->count == 0)
        return;

    uint32_t mask = (uint32_t)set->capacity - 1;
    uint32_t index = string->hash & mask;

    for (;;) {
        ObjString *entry = set->entries[index];

        if (entry == NULL) {
            return;
        }
        if (entry == string) {
            set->entries[index] = STRING_TOMBSTONE;
            set->tombstones++;
            set->count--;
            return;
        }

        index = (index + 1) & mask;
    }
}

void noxStringSetShrink(VM *vm, StringSet *set) {
    // The same measure as in noxStringSetAdd: under an eighth of what a
    // set this size may hold.
    int capacity = set->capacity;
    while (capacity > ARRAY_MAX_CAPACITY && set->count + 1 <= capacity * TABLE_MAX_LOAD / 8) {
        capacity /= 2;
    }
    // Only while an entry is empty: stringSetResize then gives up quietly
    // if it gets no memory. A set full of marks is rehashed by the next
    // string anyway.
    if (capacity < set->capacity && set->count + set->tombstones + 1 < set->capacity) {
        stringSetResize(vm, set, capacity);
    }
}

void noxFreeTable(VM *vm, Table *table) {
    FREE_ARRAY(vm, Field, table->fields, table->capacity);
    noxInitTable(table);
}
