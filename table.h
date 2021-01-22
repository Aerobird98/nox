#ifndef table_h
#define table_h

#include "common.h"
#include "value.h"

typedef struct sEntry {
    ObjString *key;  // clear? -> ??.
    Value value;
} Entry;

typedef struct sTable {
    int count;
    int capacity;
    Entry *entries;  // clear? -> ??.
} Table;

void initTable(Table *table);
void freeTable(Table *table);

bool tableGet(Table *table, ObjString *key, Value *value);
bool tableSet(Table *table, ObjString *key, Value value);
bool tableDel(Table *table, ObjString *key);

uint32_t tableHashString(const char *key, int length);
ObjString *tableFindString(Table *table, const char *key, int length, uint32_t hash);

#endif
