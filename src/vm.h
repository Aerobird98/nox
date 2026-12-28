#ifndef nox_vm_h
#define nox_vm_h

#include "common.h"
#include "compiler.h"
#include "nox.h"
#include "object.h"
#include "stringset.h"
#include "value.h"

// How many slots a native function may push without calling nox_check_stack.
#define NOX_MIN_STACK 20

// Spare slots every running frame has beyond its own maxSlots. The VM keeps
// a temporary alive by pushing it (a new string while it is interned, say),
// and run() holds pointers into the stack: with this room such a push never
// grows, and so never moves, the stack under a running frame.
#define NOX_FRAME_SLACK 4

// The name a class stores its `-` of one operand under.
#define NOX_UNARY_MINUS "unary -"
#define NOX_ERROR_ROOTS 6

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

// Everything a thread of execution owns. The VM has the running one's
// (exec); a fiber that is not running keeps its own.
typedef struct {
    CallFrame *frames;
    int frameCount;
    int frameCapacity;
    Value *stack;
    Value *stackTop;
    int stackCapacity;
    ObjUpvalue *upvalues;  // The open ones, which are on the stack.
    TryHandler *handlers;  // Active try blocks, innermost last.
    int handlerCount;
    int handlerCapacity;
    int apiStart;  // The C API's window of the stack starts at this slot.
} ExecState;

typedef enum {
    FIBER_NEW,        // Created, never resumed.
    FIBER_SUSPENDED,  // Stopped at a yield.
    FIBER_RUNNING,    // Running, or waiting for a fiber it resumed.
    FIBER_DONE        // Returned or failed: cannot be resumed.
} FiberStatus;

struct sObjFiber {
    Obj obj;
    ObjClosure *closure;  // The function the fiber runs.
    ExecState state;      // Stale while the fiber is the running one.
    FiberStatus status;
    ObjFiber *caller;  // The fiber that resumed this one (NULL: the main one).
    int scanned;       // Frames and stack slots the collector has marked so far.
};

typedef enum eGCState {
    GC_PAUSE,
    GC_MARK,
    GC_SWEEP
} GCState;

// What the host said about a userdata type (nox_set_userdata_fields,
// nox_set_userdata_access): how `userdata.name` is read and assigned.
// Declared outside the VM so that the sources also compile as C++.
typedef struct {
    const char *tag;
    ObjMap *fields;  // Shared by the type; may be NULL.
    ObjNative *get;  // Asked for what the fields do not have; may be NULL.
    ObjNative *set;  // Called to assign a field; may be NULL.
} UserdataType;

// The first four are filled when a module of the type's name is registered;
// the methods of fibers belong to no module.
enum { METHODS_STRING, METHODS_LIST, METHODS_MAP, METHODS_NUMBER, METHODS_FIBER, NOX_TYPE_METHODS };

// A C function that is running: which one, and where it was called from.
typedef struct {
    ObjNative *native;
    ObjFiber *fiber;  // The fiber that called it; NULL outside any.
    int frameCount;   // How many frames that stack had then.
} NativeCall;

// What is known of a global variable beside its value.
typedef struct {
    ObjString *name;  // Kept alive by the map of globals.
    int constant;     // 0, or for a constant the compilation that declared it with `def` or `import`; -1: built in.
    int declared;     // The compilation that last declared it.
    bool assigned;    // Some compiled code assigns to it.
    bool imported;    // An import declared it: another script may import into it again.
} GlobalInfo;

struct NoxVM {
    NoxConfig config;

    Compiler *compiler;
    struct sCheck *check;  // What nox_check is finding out, while it does.
    // The names the scripts checked so far give a value under: the
    // members of their classes, the keys of their maps, the fields they
    // assign to (noxCheckField). In order once a check has reported.
    struct sCheckName *checkFields;
    int checkFieldCount;
    int checkFieldCapacity;
    // What nox_profile_start is measuring, while it does: here, not behind
    // the public API, because its hook runs at every statement.
    struct sProfile *profile;
    // The debugger of nox_debug_attach, while one is: here for the same
    // reason.
    struct sDebugger *debugger;

    // What is running: the main thread of the script, or a fiber.
    ExecState exec;

    // Globals live in an array, indexed by slot numbers that the compiler
    // resolves once; the map has each name with its slot (a number).
    ObjMap *globals;
    ValueArray globalValues;
    GlobalInfo *globalInfo;  // One for each of globalValues.
    int globalInfoCapacity;
    char indexMessage[80];  // The last "index out of bounds" message.
    int compilations;  // How many compilations have started.
    StringSet strings;
    ObjMap *modules;  // Imported modules: name -> the value the module returned.
    ObjMap *classes;  // Each class by its path ("module.Name"): the last one declared.

    // Where `value->name(...)` finds `name` for a value that is not an
    // object: the registered modules called string, list, map and math
    // (for numbers), or NULL (see nox_register_module).
    ObjMap *typeMethods[NOX_TYPE_METHODS];

    Obj *objects;

    // Garbage collector state (see memory.c).
    size_t bytesAllocated;
    size_t nextGC;
    GCState gcState;
    uint8_t gcWhite;      // The white new objects get: GC_WHITE0 or GC_WHITE1.
    Obj **sweepCursor;    // Where the sweep goes on: the link to the next object.
    size_t gcDebt;        // Bytes allocated since the last step of a cycle.
    size_t gcWork;        // Work done so far in the step that is running.
    size_t gcLive;        // Bytes that survived marking, less what the sweep freed.
    int gcPause;          // Tuning, in percent: see NOX_GC_PAUSE
    int gcStepMultiplier; // and NOX_GC_STEP_MULTIPLIER.
    bool gcStopped;       // The host turned automatic collection off.
    bool gcRunning;       // Inside the collector: no step starts another.
    // The running stack is the one root that can be long. Its frames below
    // gcCleanFrames have been waiting on a call since the collector last
    // marked them, so nothing in them has changed (stores through upvalues
    // go through the write barrier): they are marked a piece at a time and
    // never looked at again in the cycle. gcFramesMarked and gcSlotsMarked
    // say how far that has got. A return into a clean frame lowers
    // gcCleanFrames; returnStop makes the interpreter notice, at the cost of
    // the one comparison it does on a return anyway.
    int gcCleanFrames;
    int gcFramesMarked;
    int gcSlotsMarked;
    int runBase;          // Where the innermost run() stops.
    int returnStop;       // max(runBase, gcCleanFrames).
    int gcFinishTries;    // Times the end of marking was put off this cycle.
    bool gcChunked;       // Long objects are marked in pieces (see nextPiece).
    uint8_t gcVerifying;  // Stress builds: checking (GC_VERIFY_...), not marking.
#ifdef NOX_STRESS_GC
    Obj **gcHeapIndex;    // GC_VERIFY_HEAP: every object, sorted by address.
    int gcHeapCount;
    int gcHeapTurn;       // Cycles since the heap was last checked.
#endif
#ifdef NOX_GC_TRACE
    struct {
        double start, total, longest;
        int cycles, pauses;
        size_t peak;
    } gcTrace;
#endif
    Obj **grayStack;
    int grayCount;
    int grayCapacity;

    // The native function running right now, for error messages.
    ObjNative *native;
    int nativeDepth;
    // The C functions that are running, outermost first: a stack trace
    // shows them between the functions that called them and the ones they
    // called. Never more than nativeDepth.
    NativeCall nativeCalls[NOX_MAX_NATIVE_DEPTH];
    int nativeCallCount;

    ErrorState errorState;
    char errorMessage[512];
    char errorKind[32];  // The kind of the pending error: "argument", ...
    // The value a try's else block receives; nil when there is none.
    Value errorValue;
    // Set when a pending error was raised with a value (nox_raise).
    bool errorHasValue;
    // Keeps the pieces of an error value alive while it is being built.
    Value errorRoots[NOX_ERROR_ROOTS];
    // Where in its source the compile error or check finding being
    // reported is (nox_error_span): a byte offset, or -1, and a length.
    int errorOffset;
    int errorLength;

    // The running fiber (NULL: the main one), the main one's state while a
    // fiber runs, and how many try blocks the fibers waiting below have.
    ObjFiber *fiber;
    ExecState mainState;
    int outerHandlers;

    NoxHandle *handles;

    uint64_t randomState;  // For math.random.

    // By tag; see UserdataType.
    UserdataType *userdataTypes;
    int userdataTypeCount;
    int userdataTypeCapacity;

    // Given back to the allocator when it runs out of memory, so that the
    // script can be stopped in an orderly way (see memory.c).
    void *reserve;

    // Small allocations (see "Pools" in memory.c): for each size the pages
    // with a free piece, the pages that are entirely free, and the blocks.
    void *poolPages[NOX_POOL_MAX / NOX_POOL_STEP];
    void *poolEmpty;
    int poolEmptyCount;
    void *poolBlocks;

    // The error of the host's last failed call, for nox_get_error.
    Value lastError;
    // nox_set_report: whether uncaught errors are written down, and the
    // last one (raw memory, owned by the VM).
    bool reporting;
    char *report;

    // What the host asks of running scripts, looked at when [poll] counts
    // down to zero (see pollSignals in vm.c).
    volatile int interrupted;  // Set by nox_interrupt, maybe from another thread.
    bool heapExceeded;         // The heap grew past config.maxHeap.
    bool memoryFailed;         // The allocator failed; the reserve was used.
    bool uncatchable;          // The error being raised stops the script.
    // nox_yield: the running native asked for its fiber to be suspended when
    // it returns (yieldPending), and callNative agreed and handed the value
    // to the interpreter loop by failing the call (yielding).
    bool yieldPending;
    bool yielding;
    int fiberDepth;            // nativeDepth right inside the running fiber.
    long stepLimit;            // Loop iterations and calls per host call; 0: no limit.
    long stepsLeft;
    int poll;

    // nox_set_hook and nox_set_debug. The hook is called by OP_HOOK alone,
    // an instruction only scripts compiled under nox_set_debug have:
    // nothing else that runs looks at any of this.
    NoxHookFn hook;
    int hookMask;
    bool inHook;
    bool debugMarks;           // nox_set_debug: compile OP_HOOK into scripts.
};

// Sets up [vm], which is all zeros but for its reserve.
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

// Asks the host's loader, which there must be, for the source of a module
// and leaves it on the stack. False, with nothing pushed, if there is none
// or the loader failed; its error is then left to raise (errorState).
bool noxPushSource(VM *vm, const char *name);

// The name of the kind of value at API [index] as `type` gives it to a
// script: a class, an object and a module are not called maps.
const char *noxKindName(VM *vm, int index);
// Reports that argument [arg] of the running native is not [expected]; 0.
int noxExpected(VM *vm, int arg, const char *expected);

// Whether [a] equals [b] the way `==` says, asking the type of [a] when it
// has operators: 1 for yes, 0 for no, -1 after an error. This may run
// script code, so both values must be reachable by the collector.
int noxEqualValues(VM *vm, Value a, Value b);

// Whether the `==` of the type of [a] calls [b] equal: 1, 0, -1 after an
// error, -2 if [a] is not of a type with one or that is not asked about a
// value like [b].
int noxAskEqual(VM *vm, Value a, Value b);

// Whether [a] is less than [b] by the `<` of the type of [a]: 1, 0, -1
// after an error (also when the type has no `<`), -2 if [a] is not of a
// type with operators.
int noxLessValues(VM *vm, Value a, Value b);

// The index of the first item of [list] from [start] on that [value]
// equals (see noxEqualValues), -1 if there is none, -2 after an error.
int noxFindInList(VM *vm, ObjList *list, Value value, int start);

int noxGlobalSlot(VM *vm, ObjString *name);
// A new fiber that will run [closure], which must be reachable (e.g. on the
// stack) during the call.
ObjFiber *noxNewFiber(VM *vm, ObjClosure *closure);
void noxFreeExecState(VM *vm, ExecState *state);

// The stack slot for a C API index, or NULL if there is no value there.
Value *noxApiSlot(VM *vm, int index);

// Read and write `object[key]`. They return NULL, or an error message:
// noxOutOfMemory when there is no memory for the result.
const char *noxGetIndex(VM *vm, Value object, Value key, Value *result);
const char *noxSlice(VM *vm, Value object, Value start, Value end, Value *result);
const char *noxSetIndex(VM *vm, Value object, Value key, Value value);
extern const char noxOutOfMemory[];

void noxSetUserdataFields(VM *vm, const char *tag, ObjMap *fields);
void noxSetUserdataAccess(VM *vm, const char *tag, NoxCFunction get, NoxCFunction set);
// What the host said about the userdata type [tag]; NULL if nothing.
UserdataType *noxFindUserdataType(VM *vm, const char *tag);
// The fields shared by the userdata type [tag]; NULL if none.
ObjMap *noxUserdataFields(VM *vm, const char *tag);

/* Runs [look] on an empty stack window above everything the script has, as a
   hook, and tells the hook of nox_set_hook of [event]. */
void noxWithWindow(VM *vm, void (*look)(VM *vm, void *data), void *data);
void noxRunHook(VM *vm, int event);

NoxResult noxInterpret(VM *vm, const char *identifier, const char *source);
NoxResult noxLoad(VM *vm, const char *identifier, const char *source);

#endif
