#include "table.h"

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
    Field *fields = ALLOCATE_ARRAY(vm, Field, capacity);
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

void noxTableShrink(VM *vm, Table *table) {
    if (table->capacity <= ARRAY_MAX_CAPACITY) {
        return;
    }

    int live = 0;
    for (int i = 0; i < table->capacity; i++) {
        if (table->fields[i].key != NULL) {
            live++;
        }
    }
    // Only when it is under an eighth full, and then to under three
    // eighths: far from growing again, so a table whose size goes up and
    // down a little is left alone.
    if (live >= table->capacity / 8) {
        return;
    }
    int capacity = ARRAY_MAX_CAPACITY;
    while (live > capacity * TABLE_MAX_LOAD / 2) {
        capacity *= ARRAY_GROW_FACTOR;
    }

    Field *fields = (Field *)noxTryReallocate(vm, NULL, 0, sizeof(Field) * (size_t)capacity);
    if (fields == NULL) {
        return;
    }
    for (int i = 0; i < capacity; i++) {
        fields[i].key = NULL;
        fields[i].value = NIL_VAL;
    }
    for (int i = 0; i < table->capacity; i++) {
        Field *field = &table->fields[i];
        if (field->key != NULL) {
            Field *dest = tableFindField(fields, capacity, field->key);
            dest->key = field->key;
            dest->value = field->value;
        }
    }

    FREE_ARRAY(vm, Field, table->fields, table->capacity);
    table->fields = fields;
    table->capacity = capacity;
    table->count = live;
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

ObjString *noxTableFindString(Table *table, const char *key, int length, uint32_t hash) {
    if (table->count == 0)
        return NULL;

    uint32_t index = hash & (table->capacity - 1);

    for (;;) {
        Field *field = &table->fields[index];

        if (field->key == NULL) {
            // Stop if we find an empty non-tombstone field.
            if (IS_NIL(field->value))
                return NULL;
        } else if (field->key->length == length && field->key->hash == hash && memcmp(field->key->chars, key, length) == 0) {
            // We found it.
            return field->key;
        }

        index = (index + 1) & (table->capacity - 1);
    }
}

void noxFreeTable(VM *vm, Table *table) {
    FREE_ARRAY(vm, Field, table->fields, table->capacity);
    noxInitTable(table);
}
