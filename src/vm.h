#ifndef nox_vm_h
#define nox_vm_h

#include "common.h"
#include "compiler.h"
#include "nox.h"
#include "object.h"
#include "table.h"
#include "value.h"

// How many slots a native function may push without calling nox_check_stack.
#define NOX_MIN_STACK 20

// How deeply C and the VM may call each other (native -> nox_call -> ...).
#define NOX_MAX_NATIVE_DEPTH 200
#define NOX_MAX_TRY          256

struct NoxHandle {
    Value value;
    struct NoxHandle *prev;
    struct NoxHandle *next;
};

typedef enum eErrorState {
    ERROR_NONE,
    ERROR_PENDING,  // A native reported an error that is not raised yet.
    ERROR_RAISED    // An error was reported and is unwinding to the host.
} ErrorState;

typedef struct sCallFrame {
    ObjClosure *closure;
    uint8_t *ip;
    Value *slots;
    ObjString *module;  // The module this frame runs the top level of, or NULL.
} CallFrame;

// A try block being executed: where to resume, and what to unwind to.
typedef struct {
    int frameCount;  // Frames when the try began; its own frame is the last.
    int stackSlot;   // Stack height when the try began.
    uint8_t *ip;     // The start of the else block.
} TryHandler;

struct NoxVM {
    NoxConfig config;

    Compiler *compiler;

    CallFrame *frames;
    int frameCount;
    int frameCapacity;

    Value *stack;
    Value *stackTop;
    int stackCapacity;

    Table globals;
    Table strings;
    Table modules;  // Imported modules: name -> the value the module returned.

    Obj *objects;

    // Garbage collector state.
    size_t bytesAllocated;
    size_t nextGC;
    Obj **grayStack;
    int grayCount;
    int grayCapacity;

    ObjUpvalue *upvalues;  // The list of open-upvalues (on stack).

    // The C API's window of the stack starts at this slot.
    int apiStart;
    // The native function running right now, for error messages.
    ObjNative *native;
    int nativeDepth;

    ErrorState errorState;
    char errorMessage[512];
    // The value a try's else block receives; nil when there is none.
    Value errorValue;
    // Set when a pending error was raised with a value (nox_raise).
    bool errorHasValue;

    // Active try blocks, innermost last.
    TryHandler handlers[NOX_MAX_TRY];
    int handlerCount;

    NoxHandle *handles;

    uint64_t randomState;  // For math.random.
};

void noxInitVM(VM *vm, const NoxConfig *config);
void noxFreeVM(VM *vm);
/* Push and pop a value, e.g. to keep a new object alive across an allocation. */
void noxPush(VM *vm, Value value);
Value noxPop(VM *vm);

/* Make room for [needed] more values above stackTop. False (with a "Stack
   overflow" error reported) if the stack cannot grow that far. */
bool noxEnsureStack(VM *vm, int needed);

/* Call the value at stackTop[-argCount - 1] and run it to completion,
   leaving its result in place of the callee and arguments. */
NoxResult noxCall(VM *vm, int argCount);

// The stack slot for a C API index, or NULL if there is no value there.
Value *noxApiSlot(VM *vm, int index);

// Read and write `object[key]`. They return NULL, or an error message.
const char *noxGetIndex(VM *vm, Value object, Value key, Value *result);
const char *noxSetIndex(VM *vm, Value object, Value key, Value value);

NoxResult noxInterpret(VM *vm, const char *identifier, const char *source);

#endif
