#ifndef nox_vm_h
#define nox_vm_h

#include "common.h"
#include "compiler.h"
#include "nox.h"
#include "object.h"
#include "table.h"
#include "value.h"

typedef struct sCallFrame {
    ObjClosure *closure;
    uint8_t *ip;
    Value *slots;
} CallFrame;

struct NoxVM {
    Compiler *compiler;

    CallFrame *frames;
    int frameCount;
    int frameCapacity;

    Value *stack;
    Value *stackTop;
    int stackCapacity;

    Table globals;
    Table strings;

    Obj *objects;

    // Garbage collector state.
    size_t bytesAllocated;
    size_t nextGC;
    Obj **grayStack;
    int grayCount;
    int grayCapacity;

    ObjUpvalue *upvalues;  // The list of open-upvalues (on stack).
};

void noxInitVM(VM *vm);
void noxFreeVM(VM *vm);
/* Push and pop a value, e.g. to keep a new object alive across an allocation. */
void noxPush(VM *vm, Value value);
Value noxPop(VM *vm);

void noxDefineNative(VM *vm, const char *identifier, NativeFn native);

NoxResult noxInterpret(VM *vm, const char *identifier, const char *source);

#endif
