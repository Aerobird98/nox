#include "table.h"

#include "memory.h"
#include "object.h"

void noxInitTable(Table *table) {
    table->count = 0;
    table->capacity = 0;
    table->fields = NULL;
}

static Field *tableFindField(Field *fields, int capacity, ObjString *key) {
    uint32_t index = key->hash & (capacity - 1);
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
        } else if (field->key == key) {
            // We found the key.
            return field;
        }

        index = (index + 1) & (capacity - 1);
    }
}

static void tableAdjustCapacity(Table *table, int capacity) {
    Field *fields = ALLOCATE_ARRAY(Field, capacity);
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

    FREE_ARRAY(Field, table->fields, table->capacity);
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

bool noxTableSet(Table *table, ObjString *key, Value value) {
    if (table->count + 1 > table->capacity * TABLE_MAX_LOAD) {
        int capacity = GROW_CAPACITY(table->capacity);
        tableAdjustCapacity(table, capacity);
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

void noxFreeTable(Table *table) {
    FREE_ARRAY(Field, table->fields, table->capacity);
    noxInitTable(table);
}
