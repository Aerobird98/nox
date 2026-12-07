#ifndef nox_value_h
#define nox_value_h

#include "common.h"

typedef struct sObj Obj;
typedef struct sObjString ObjString;

typedef enum eValueType {
    VAL_NUMBER,
    VAL_BOOL,
    VAL_NIL,
    VAL_OBJ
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

typedef struct sValueArray {
    int count;
    int capacity;
    Value *values;
} ValueArray;

void noxInitValueArray(ValueArray *array);
void noxWriteValueArray(VM *vm, ValueArray *array, Value value);
void noxFreeValueArray(VM *vm, ValueArray *array);

bool noxValuesEqual(Value a, Value b);

static inline bool noxValueFalsey(Value value) {
    return IS_NIL(value) || (IS_BOOL(value) && !AS_BOOL(value));
}

#endif
