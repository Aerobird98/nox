#ifndef value_h
#define value_h

#include "common.h"

typedef enum eObjType {
    OBJ_STRING,
    OBJ_NATIVE,
    OBJ_FUNCTION,
    OBJ_UPVALUE,
    OBJ_CLOSURE,
} ObjType;

typedef struct sObj {
    ObjType type;
    struct sObj *next;
} Obj;

typedef enum eValueType {
    VAL_NUMBER,
    VAL_BOOL,
    VAL_NIL,
    VAL_OBJ
} ValueType;

typedef struct sValue {
    ValueType type;
    union uAs {
        bool boolean;
        double number;
        Obj *obj;
    } As;
} Value;

typedef struct sObjString {
    Obj obj;
    char *chars;
    int length;
    uint32_t hash;
} ObjString;

typedef struct sObjUpvalue {
    Obj obj;
    Value *location;
    Value closed;
    struct sObjUpvalue *next;
} ObjUpvalue;

typedef struct sValueArray {
    int count;
    int capacity;
    Value *values;
} ValueArray;

typedef struct sByteArray {
    int count;
    int capacity;
    uint8_t *values;
} ByteArray;

typedef struct sIntArray {
    int count;
    int capacity;
    int *values;
} IntArray;

typedef struct sChunk {
    ByteArray bytes;
    IntArray lines;
    ValueArray constants;
} Chunk;

typedef struct sObjFunction {
    Obj obj;
    ObjString *identifier;
    Chunk chunk;
    int arity;
    int upvalueCount;
} ObjFunction;

typedef struct sObjClosure {
    Obj obj;
    ObjFunction *function;
    ObjUpvalue **upvalues;
    int upvalueCount;
} ObjClosure;

typedef Value (*NativeFn)(int argCount, Value *args);

typedef struct sObjNative {
    Obj obj;
    ObjString *identifier;
    int arity;
    NativeFn function;
} ObjNative;

#define IS_NUMBER(value) ((value).type == VAL_NUMBER)
#define IS_BOOL(value) ((value).type == VAL_BOOL)
#define IS_NIL(value) ((value).type == VAL_NIL)
#define IS_OBJ(value) ((value).type == VAL_OBJ)

#define AS_NUMBER(value) ((value).As.number)
#define AS_BOOL(value) ((value).As.boolean)
#define AS_OBJ(value) ((value).As.obj)

#define NUMBER_VAL(value) ((Value){VAL_NUMBER, {.number = value}})
#define BOOL_VAL(value) ((Value){VAL_BOOL, {.boolean = value}})
#define NIL_VAL ((Value){VAL_NIL, {.number = 0}})
#define OBJ_VAL(object) ((Value){VAL_OBJ, {.obj = (Obj *)object}})

#define OBJ_TYPE(value) (AS_OBJ(value)->type)

static inline bool isObjType(Value value, ObjType type) {
    return IS_OBJ(value) && OBJ_TYPE(value) == type;
}

#define IS_OBJ_TYPE(value, type) (isObjType(value, type))

#define IS_STRING(value) (IS_OBJ_TYPE(value, OBJ_STRING))
#define IS_NATIVE(value) (IS_OBJ_TYPE(value, OBJ_NATIVE))
#define IS_FUNCTION(value) (IS_OBJ_TYPE(value, OBJ_FUNCTION))
#define IS_CLOSURE(value) (IS_OBJ_TYPE(value, OBJ_CLOSURE))

#define AS_STRING(value) ((ObjString *)AS_OBJ(value))
#define AS_CSTRING(value) (((ObjString *)AS_OBJ(value))->chars)
#define AS_NATIVE(value) (((ObjNative *)AS_OBJ(value)))
#define AS_FUNCTION(value) ((ObjFunction *)AS_OBJ(value))
#define AS_CLOSURE(value) ((ObjClosure *)AS_OBJ(value))

void printValue(Value value);

#endif
