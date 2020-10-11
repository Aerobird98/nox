#ifndef clox_object_h
#define clox_object_h

#include "common.h"

typedef enum eOpCode
{
    OP_CONSTANT,
    OP_NIL,
    OP_TRUE,
    OP_FALSE,
    OP_POP,
    OP_POPN,
    OP_GET_LOCAL,
    OP_SET_LOCAL,
    OP_GET_UPVALUE,
    OP_SET_UPVALUE,
    OP_CLOSE_UPVALUE,
    OP_CLOSE_UPVALUES,
    OP_GET_GLOBAL,
    OP_DEFINE_GLOBAL,
    OP_SET_GLOBAL,
    OP_EQUAL,
    OP_NOT_EQUAL,
    OP_GREATER,
    OP_GREATER_EQUAL,
    OP_LESS,
    OP_LESS_EQUAL,
    OP_ADD,
    OP_CONCAT,
    OP_SUBTRACT,
    OP_MULTIPLY,
    OP_DIVIDE,
    OP_NOT,
    OP_NEGATE,
    OP_PRINT,
    OP_JUMP,
    OP_AND,
    OP_OR,
    OP_LOOP,
    OP_CALL,
    OP_CLOSURE,
    OP_RETURN,
} OpCode;

typedef enum eObjType
{
    OBJ_STRING,
    OBJ_UPVALUE,
    OBJ_FUNCTION,
    OBJ_CLOSURE,
    OBJ_COLLECTION
} ObjType;

typedef struct sObj
{
    ObjType type;
    struct sObj *next;
} Obj;

typedef enum eValueType
{
    VAL_NUMBER,
    VAL_BOOL,
    VAL_NIL,
    VAL_OBJ
} ValueType;

typedef struct sValue
{
    ValueType type;
    union uAs
    {
        bool boolean;
        double number;
        Obj *obj;
    } As;
} Value;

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

typedef struct sValueArray
{
    int capacity;
    int count;
    Value *values;
} ValueArray;

typedef struct sChunk
{
    int count;
    int capacity;
    uint8_t *code;
    int *lines;
    ValueArray constants;
} Chunk;

void initChunk(Chunk *chunk);
void freeChunk(Chunk *chunk);
void writeChunk(Chunk *chunk, uint8_t byte, int line);
int addConstant(Chunk *chunk, Value value);

void initValueArray(ValueArray *array);
void writeValueArray(ValueArray *array, Value value);
void freeValueArray(ValueArray *array);
void printValue(Value value);
bool valuesEqual(Value a, Value b);

typedef struct sObjString
{
    Obj obj;
    int length;
    char *chars;
    uint32_t hash;
} ObjString;

typedef struct sObjUpvalue
{
    Obj obj;
    Value *location;
    Value closed;
    struct sObjUpvalue *next;
} ObjUpvalue;

typedef struct sObjFunction
{
    Obj obj;
    int arity;
    int upvalueCount;
    Chunk chunk;
    ObjString *name;
} ObjFunction;

typedef struct sObjClosure
{
    Obj obj;
    ObjFunction *function;
    ObjUpvalue **upvalues;
    int upvalueCount;
} ObjClosure;

typedef struct sObjCollection
{
    Obj obj;
} ObjCollection;

#define OBJ_TYPE(value) (AS_OBJ(value)->type)

#define IS_STRING(value) isObjType(value, OBJ_STRING)
#define IS_FUNCTION(value) isObjType(value, OBJ_FUNCTION)
#define IS_CLOSURE(value) isObjType(value, OBJ_CLOSURE)
#define IS_COLLECTION(value) isObjType(value, OBJ_COLLECTION)

#define AS_STRING(value) ((ObjString *)AS_OBJ(value))
#define AS_CSTRING(value) (((ObjString *)AS_OBJ(value))->chars)
#define AS_FUNCTION(value) ((ObjFunction *)AS_OBJ(value))
#define AS_CLOSURE(value) ((ObjClosure *)AS_OBJ(value))
#define AS_COLLECTION(value) ((ObjCollection *)AS_OBJ(value))

ObjString *takeString(char *chars, int length);
ObjString *copyString(const char *chars, int length);

ObjUpvalue *newUpvalue(Value *slot);
ObjFunction *newFunction();
ObjClosure *newClosure(ObjFunction *function);
ObjCollection *newCollection();

void printObject(Value value);
void freeObjects();

static inline bool isObjType(Value value, ObjType type)
{
    return IS_OBJ(value) && AS_OBJ(value)->type == type;
}

#endif