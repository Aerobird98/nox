#ifndef nox_object_h
#define nox_object_h

#include "chunk.h"
#include "common.h"
#include "nox.h"
#include "value.h"

typedef enum eObjType {
    OBJ_STRING,
    OBJ_NATIVE,
    OBJ_FUNCTION,
    OBJ_UPVALUE,
    OBJ_CLOSURE,
    OBJ_USERDATA
} ObjType;

struct sObj {
    ObjType type;
    bool isMarked;
    size_t size;
    struct sObj *next;
};

struct sObjString {
    Obj obj;
    int length;
    char *chars;
    uint32_t hash;
};

typedef struct sObjNative {
    Obj obj;
    ObjString *identifier;
    NoxCFunction function;
} ObjNative;

typedef struct sObjFunction {
    Obj obj;
    ObjString *identifier;
    Chunk chunk;
    int arity;
    int upvalueCount;
    int maxSlots;  // The most stack slots the function needs, including slot zero.
} ObjFunction;

typedef struct sObjUpvalue {
    Obj obj;
    struct sObjUpvalue *next;
    Value *location;
    Value closed;
} ObjUpvalue;

typedef struct sObjClosure {
    Obj obj;
    ObjFunction *function;
    ObjUpvalue **upvalues;
    int upvalueCount;
} ObjClosure;

// A block of memory owned by C code, freed (after its finalizer runs) when the
// GC finds it unreachable.
typedef struct sObjUserdata {
    Obj obj;
    const char *tag;
    NoxFinalizer finalizer;
    size_t size;
    union {
        // Forces the data to be aligned for any C type.
        double d;
        long long l;
        void *p;
    } data[];
} ObjUserdata;

#define OBJ_TYPE(value) (AS_OBJ(value)->type)

static inline bool isObjType(Value value, ObjType type) {
    return IS_OBJ(value) && OBJ_TYPE(value) == type;
}

#define IS_OBJ_TYPE(value, type) (isObjType(value, type))

#define IS_STRING(value)   (IS_OBJ_TYPE(value, OBJ_STRING))
#define IS_NATIVE(value)   (IS_OBJ_TYPE(value, OBJ_NATIVE))
#define IS_FUNCTION(value) (IS_OBJ_TYPE(value, OBJ_FUNCTION))
#define IS_CLOSURE(value)  (IS_OBJ_TYPE(value, OBJ_CLOSURE))
#define IS_USERDATA(value) (IS_OBJ_TYPE(value, OBJ_USERDATA))

#define AS_STRING(value)   ((ObjString *)AS_OBJ(value))
#define AS_NATIVE(value)   (((ObjNative *)AS_OBJ(value)))
#define AS_FUNCTION(value) ((ObjFunction *)AS_OBJ(value))
#define AS_CLOSURE(value)  ((ObjClosure *)AS_OBJ(value))
#define AS_USERDATA(value) ((ObjUserdata *)AS_OBJ(value))

ObjString *noxCopyString(VM *vm, const char *chars, int length);
ObjString *noxTakeString(VM *vm, char *chars, int length);
ObjString *noxStringifyValue(VM *vm, Value value);

ObjNative *noxNewNative(VM *vm, NoxCFunction function, ObjString *identifier);
ObjUserdata *noxNewUserdata(VM *vm, size_t size, const char *tag, NoxFinalizer finalizer);
ObjFunction *noxNewFunction(VM *vm, ObjString *identifier);
ObjUpvalue *noxNewUpvalue(VM *vm, Value *slot);
ObjClosure *noxNewClosure(VM *vm, ObjFunction *function);

void noxFreeObject(VM *vm, Obj *object);

#endif
