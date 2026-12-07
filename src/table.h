#ifndef nox_table_h
#define nox_table_h

#include "common.h"
#include "value.h"

typedef struct sField {
    ObjString *key;
    Value value;
} Field;

typedef struct sTable {
    int count;
    int capacity;
    Field *fields;
} Table;

void noxInitTable(Table *table);
void noxFreeTable(VM *vm, Table *table);
bool noxTableGet(Table *table, ObjString *key, Value *value);
bool noxTableSet(VM *vm, Table *table, ObjString *key, Value value);
bool noxTableDel(Table *table, ObjString *key);
ObjString *noxTableFindString(Table *table, const char *key, int length, uint32_t hash);

#endif
