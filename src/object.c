#include "object.h"

#include "memory.h"
#include "table.h"
#include "vm.h"

static Obj *allocateObject(VM *vm, size_t size, ObjType type) {
    Obj *object = (Obj *)noxReallocate(vm, NULL, 0, size);
    object->type = type;
    object->isMarked = false;
    object->size = size;
    object->next = vm->objects;
    vm->objects = object;

#ifdef DEBUG_TRACE_MEMORY
    printf("Allocate %ld %p %d.\n", (long int)size, (void *)object, object->type);
#endif

    return object;
}

#define ALLOCATE_OBJ(vm, type, objType) (type *)allocateObject(vm, sizeof(type), objType)

static ObjString *allocateString(VM *vm, char *chars, int length, uint32_t hash) {
    ObjString *string = ALLOCATE_OBJ(vm, ObjString, OBJ_STRING);
    string->length = length;
    string->chars = chars;
    string->hash = hash;

    noxPush(vm, OBJ_VAL(string));
    noxTableSet(vm, &vm->strings, string, NIL_VAL);
    noxPop(vm);

    return string;
}

static uint32_t hashString(const char *key, int length) {
    uint32_t hash = 2166136261u;

    for (int i = 0; i < length; i++) {
        hash ^= key[i];
        hash *= 16777619;
    }

    return hash;
}

ObjString *noxTakeString(VM *vm, char *chars, int length) {
    uint32_t hash = hashString(chars, length);
    ObjString *interned = noxTableFindString(&vm->strings, chars, length, hash);

    if (interned != NULL) {
        FREE_ARRAY(vm, char, chars, length + 1);
        return interned;
    }

    return allocateString(vm, chars, length, hash);
}

ObjString *noxCopyString(VM *vm, const char *chars, int length) {
    uint32_t hash = hashString(chars, length);
    ObjString *interned = noxTableFindString(&vm->strings, chars, length, hash);

    if (interned != NULL) {
        return interned;
    }

    char *heapChars = ALLOCATE_ARRAY(vm, char, length + 1);
    memcpy(heapChars, chars, length);
    heapChars[length] = '\0';

    return allocateString(vm, heapChars, length, hash);
}

static ObjString *stringifyObject(VM *vm, Value value) {
    switch (OBJ_TYPE(value)) {
        case OBJ_STRING: {
            return AS_STRING(value);
        }
        case OBJ_NATIVE: {
            return AS_NATIVE(value)->identifier;
        }
        case OBJ_FUNCTION: {
            return AS_FUNCTION(value)->identifier;
        }
        case OBJ_UPVALUE: {
            return noxCopyString(vm, "upvalue", 7);
        }
        case OBJ_CLOSURE: {
            return AS_CLOSURE(value)->function->identifier;
        }
        case OBJ_USERDATA: {
            return noxCopyString(vm, "userdata", 8);
        }
        default: {
            return noxCopyString(vm, "unknown", 7);
        }
    }
}

ObjString *noxStringifyValue(VM *vm, Value value) {
    switch (value.type) {
        case VAL_NUMBER: {
            char buffer[24];
            int length = sprintf(buffer, "%.14g", AS_NUMBER(value));
            return noxCopyString(vm, buffer, length);
        }
        case VAL_BOOL: {
            if (AS_BOOL(value)) {
                return noxCopyString(vm, "true", 4);
            } else {
                return noxCopyString(vm, "false", 5);
            }
        }
        case VAL_NIL: {
            return noxCopyString(vm, "nil", 3);
        }
        case VAL_OBJ: {
            return stringifyObject(vm, value);
        }
        default: {
            return noxCopyString(vm, "unknown", 7);
        }
    }
}

ObjUserdata *noxNewUserdata(VM *vm, size_t size, const char *tag, NoxFinalizer finalizer) {
    ObjUserdata *userdata = (ObjUserdata *)allocateObject(vm, sizeof(ObjUserdata) + size, OBJ_USERDATA);
    userdata->tag = tag;
    userdata->finalizer = finalizer;
    userdata->size = size;
    memset(userdata->data, 0, size);
    return userdata;
}

ObjNative *noxNewNative(VM *vm, NoxCFunction function, ObjString *identifier) {
    ObjNative *native = ALLOCATE_OBJ(vm, ObjNative, OBJ_NATIVE);

    native->identifier = identifier;
    native->function = function;

    return native;
}

ObjFunction *noxNewFunction(VM *vm, ObjString *identifier) {
    ObjFunction *function = ALLOCATE_OBJ(vm, ObjFunction, OBJ_FUNCTION);

    function->identifier = identifier;
    noxInitChunk(&function->chunk);
    function->arity = 0;
    function->upvalueCount = 0;
    function->maxSlots = 1;

    return function;
}

ObjUpvalue *noxNewUpvalue(VM *vm, Value *slot) {
    ObjUpvalue *upvalue = ALLOCATE_OBJ(vm, ObjUpvalue, OBJ_UPVALUE);
    upvalue->location = slot;
    upvalue->closed = NIL_VAL;
    upvalue->next = NULL;
    return upvalue;
}

ObjClosure *noxNewClosure(VM *vm, ObjFunction *function) {
    ObjUpvalue **upvalues = ALLOCATE_ARRAY(vm, ObjUpvalue *, function->upvalueCount);

    for (int i = 0; i < function->upvalueCount; i++) {
        upvalues[i] = NULL;
    }

    ObjClosure *closure = ALLOCATE_OBJ(vm, ObjClosure, OBJ_CLOSURE);
    closure->function = function;
    closure->upvalues = upvalues;
    closure->upvalueCount = function->upvalueCount;

    return closure;
}

void noxFreeObject(VM *vm, Obj *object) {
#ifdef DEBUG_TRACE_MEMORY
    printf("Free     %ld %p %d.\n", (long int)object->size, (void *)object, object->type);
#endif

    switch (object->type) {
        case OBJ_STRING: {
            ObjString *string = (ObjString *)object;
            FREE_ARRAY(vm, char, string->chars, string->length + 1);
            FREE(vm, ObjString, object);
            break;
        }
        case OBJ_NATIVE: {
            FREE(vm, ObjNative, object);
            break;
        }
        case OBJ_FUNCTION: {
            ObjFunction *function = (ObjFunction *)object;
            noxFreeChunk(vm, &function->chunk);
            FREE(vm, ObjFunction, object);
            break;
        }
        case OBJ_UPVALUE: {
            FREE(vm, ObjUpvalue, object);
            break;
        }
        case OBJ_CLOSURE: {
            ObjClosure *closure = (ObjClosure *)object;
            FREE_ARRAY(vm, ObjUpvalue *, closure->upvalues, closure->upvalueCount);
            FREE(vm, ObjClosure, object);
            break;
        }
        case OBJ_USERDATA: {
            ObjUserdata *userdata = (ObjUserdata *)object;
            if (userdata->finalizer != NULL) {
                userdata->finalizer(userdata->data);
            }
            noxReallocate(vm, object, sizeof(ObjUserdata) + userdata->size, 0);
            break;
        }
    }
}
