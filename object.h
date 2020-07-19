#ifndef clox_object_h
#define clox_object_h

#include "chunk.h"
#include "common.h"
#include "value.h"

#define OBJ_TYPE(value) (AS_OBJ(value)->type)

#define IS_STRING(value) isObjType(value, OBJ_STRING)
#define IS_FUNCTION(value) isObjType(value, OBJ_FUNCTION)
#define IS_CLOSURE(value) isObjType(value, OBJ_CLOSURE)

#define AS_STRING(value) ((ObjString *)AS_OBJ(value))
#define AS_CSTRING(value) (((ObjString *)AS_OBJ(value))->chars)
#define AS_FUNCTION(value) ((ObjFunction *)AS_OBJ(value))
#define AS_CLOSURE(value) ((ObjClosure *)AS_OBJ(value))

typedef enum eObjType
{
    OBJ_STRING,
    OBJ_UPVALUE,
    OBJ_FUNCTION,
    OBJ_CLOSURE,
} ObjType;

struct sObj
{
    ObjType type;
    struct sObj *next;
};

struct sObjString
{
    Obj obj;
    int length;
    char *chars;
    uint32_t hash;
};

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

ObjString *takeString(char *chars, int length);
ObjString *copyString(const char *chars, int length);

ObjUpvalue *newUpvalue(Value *slot);
ObjFunction *newFunction();
ObjClosure *newClosure(ObjFunction *function);

void printObject(Value value);
void freeObjects();

static inline bool isObjType(Value value, ObjType type)
{
    return IS_OBJ(value) && AS_OBJ(value)->type == type;
}

#endif