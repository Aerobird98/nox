#ifndef nox_object_h
#define nox_object_h

#include "chunk.h"
#include "common.h"
#include "map.h"
#include "nox.h"
#include "value.h"

typedef enum eObjType {
    OBJ_STRING,
    OBJ_NATIVE,
    OBJ_FUNCTION,
    OBJ_UPVALUE,
    OBJ_CLOSURE,
    OBJ_USERDATA,
    OBJ_LIST,
    OBJ_MAP,
    OBJ_FIBER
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

typedef struct sObjFiber ObjFiber;  // Defined in vm.h.

typedef struct sObjUpvalue {
    Obj obj;
    struct sObjUpvalue *next;
    Value *location;
    Value closed;
    // While open, the fiber whose stack [location] points into (NULL for the
    // main stack). Reaching the upvalue keeps that stack alive.
    ObjFiber *fiber;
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

// A growable array of values, indexed from 0.
typedef struct sObjList {
    Obj obj;
    ValueArray items;
} ObjList;

// A hash table from any value but nil and NaN to any value but nil. Entries
// are kept in insertion order in a dense array; the hash index maps a key to
// its position there.
struct sObjMap {
    Obj obj;
    MapEntry *entries;  // Deleted entries keep a nil key until compacted.
    int entryCount;     // Used entries, deleted ones included.
    int entryCapacity;
    int live;           // Entries, which is what `#` reports.
    int32_t *index;     // MAP_EMPTY, MAP_DELETED or a position in entries.
    int indexCapacity;  // Always zero or a power of two.
};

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
#define IS_LIST(value)     (IS_OBJ_TYPE(value, OBJ_LIST))
#define IS_MAP(value)      (IS_OBJ_TYPE(value, OBJ_MAP))
#define IS_FIBER(value)    (IS_OBJ_TYPE(value, OBJ_FIBER))

#define AS_STRING(value)   ((ObjString *)AS_OBJ(value))
#define AS_NATIVE(value)   (((ObjNative *)AS_OBJ(value)))
#define AS_FUNCTION(value) ((ObjFunction *)AS_OBJ(value))
#define AS_CLOSURE(value)  ((ObjClosure *)AS_OBJ(value))
#define AS_USERDATA(value) ((ObjUserdata *)AS_OBJ(value))
#define AS_LIST(value)     ((ObjList *)AS_OBJ(value))
#define AS_MAP(value)      ((ObjMap *)AS_OBJ(value))
#define AS_FIBER(value)    ((ObjFiber *)AS_OBJ(value))

ObjString *noxCopyString(VM *vm, const char *chars, int length);
ObjString *noxTakeString(VM *vm, char *chars, int length);
ObjString *noxStringifyValue(VM *vm, Value value);

ObjNative *noxNewNative(VM *vm, NoxCFunction function, ObjString *identifier);
ObjUserdata *noxNewUserdata(VM *vm, size_t size, const char *tag, NoxFinalizer finalizer);
ObjFunction *noxNewFunction(VM *vm, ObjString *identifier);
ObjUpvalue *noxNewUpvalue(VM *vm, Value *slot);
ObjClosure *noxNewClosure(VM *vm, ObjFunction *function);
Obj *noxAllocateObject(VM *vm, size_t size, ObjType type);
ObjList *noxNewList(VM *vm);
ObjMap *noxNewMap(VM *vm);

void noxFreeObject(VM *vm, Obj *object);

#endif
