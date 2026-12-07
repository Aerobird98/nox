#ifndef nox_value_h
#define nox_value_h

#include "common.h"

typedef struct sObj Obj;
typedef struct sObjString ObjString;

typedef enum eValueType {
    VAL_NUMBER,
    VAL_BOOL,
    VAL_NIL,
    VAL_OBJ,
    VAL_UNDEFINED  // Internal: a global slot not defined yet. Never escapes.
} ValueType;

typedef double Number;

typedef struct sValue {
    ValueType type;
    union uAs {
        bool boolean;
        Number number;
        Obj *obj;
    } As;
} Value;

#define IS_NUMBER(value) ((value).type == VAL_NUMBER)
#define IS_BOOL(value)   ((value).type == VAL_BOOL)
#define IS_NIL(value)    ((value).type == VAL_NIL)
#define IS_OBJ(value)    ((value).type == VAL_OBJ)

#define AS_NUMBER(value) ((value).As.number)
#define AS_BOOL(value)   ((value).As.boolean)
#define AS_OBJ(value)    ((value).As.obj)

#define NUMBER_VAL(value) ((Value){VAL_NUMBER, {.number = value}})
#define BOOL_VAL(value)   ((Value){VAL_BOOL, {.boolean = value}})
#define NIL_VAL           ((Value){VAL_NIL, {.number = 0}})
#define OBJ_VAL(object)   ((Value){VAL_OBJ, {.obj = (Obj *)object}})
#define UNDEFINED_VAL     ((Value){VAL_UNDEFINED, {.number = 0}})

typedef struct sValueArray {
    int count;
    int capacity;
    Value *values;
} ValueArray;

void noxInitValueArray(ValueArray *array);
void noxWriteValueArray(VM *vm, ValueArray *array, Value value);
void noxFreeValueArray(VM *vm, ValueArray *array);

// Inline: it is on the hot path of ==, map lookups and match.
static inline bool noxValuesEqual(Value a, Value b) {
    if (a.type != b.type) {
        return false;
    }
    switch (a.type) {
        case VAL_NUMBER:
            return AS_NUMBER(a) == AS_NUMBER(b);
        case VAL_BOOL:
            return AS_BOOL(a) == AS_BOOL(b);
        case VAL_OBJ:
            return AS_OBJ(a) == AS_OBJ(b);  // Strings are interned.
        case VAL_NIL:
        case VAL_UNDEFINED:
            return true;
    }
    return false;
}

static inline bool noxValueFalsey(Value value) {
    return IS_NIL(value) || (IS_BOOL(value) && !AS_BOOL(value));
}

#endif
