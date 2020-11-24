#ifndef vm_h
#define vm_h

#include "common.h"
#include "table.h"
#include "value.h"

typedef struct sCallFrame
{
    ObjClosure *closure;
    uint8_t *ip;
    Value *slots;
} CallFrame;

typedef struct sVM
{
    CallFrame frames[FRAMES_MAX];
    int frameCount;

    Value stack[STACK_MAX];
    Value *stackTop;

    Table globals;
    Table strings;

    Obj *objects;
    ObjUpvalue *upvalues;
} VM;

typedef enum eInterpretResult
{
    INTERPRET_OK,
    INTERPRET_COMPILE_ERROR,
    INTERPRET_RUNTIME_ERROR
} InterpretResult;

ObjString *takeString(char *chars, int length);
ObjString *copyString(const char *chars, int length);

ObjUpvalue *allocateUpvalue(Value *slot);
ObjFunction *allocateFunction();
ObjClosure *allocateClosure(ObjFunction *function);

void initVM();
void freeVM();

InterpretResult interpret(const char *source);

#endif
