#include "vm.h"

#include <limits.h>
#include <math.h>

#include "check.h"
#include "debugger.h"
#include "error.h"
#include "fmath.h"
#include "memory.h"
#include "profile.h"

#ifdef DEBUG
    #include "debug.h"
#endif

/* VM */

// How many loop iterations and calls pass between two looks at what the
// host asked for. The interpreter only counts down in between.
#define NOX_POLL_INTERVAL 1024

// Called every NOX_POLL_INTERVAL loop iterations and calls: stops the
// script when the host interrupted it, when it used up its steps or when
// the heap is over its limit. Returns false when it raised that error.
static bool pollSignals(VM *vm) {
    vm->poll = NOX_POLL_INTERVAL;

    if (vm->interrupted) {
        vm->interrupted = 0;
        noxStopScript(vm, "interrupt", "Interrupted");
        return false;
    }
    if (vm->memoryFailed) {
        // The script has been running on the reserve since the allocator
        // failed. What it frees as it unwinds is what the error is made of.
        vm->memoryFailed = false;
        noxStopScript(vm, "memory", "Out of memory");
        return false;
    }
    if (vm->heapExceeded) {
        vm->heapExceeded = false;
        noxStopScript(vm, "memory", "Out of memory: the heap limit was reached");
        return false;
    }
    if (vm->stepLimit > 0) {
        vm->stepsLeft -= NOX_POLL_INTERVAL;
        if (vm->stepsLeft <= 0) {
            noxStopScript(vm, "interrupt", "Step limit reached");
            return false;
        }
    }
    return true;
}

// Grow one of the VM's own stacks. This never starts a garbage collection, so
// pushing a value to keep it alive is always safe, even when the push has to
// grow the stack.
static void *growStack(VM *vm, void *pointer, size_t oldSize, size_t newSize) {
    void *result = noxRawReallocate(vm, pointer, newSize);
    vm->bytesAllocated += newSize - oldSize;
    return result;
}

// Whether a stack can grow to [bytes]; raises an error if not. Asked before
// growing, since growStack has no way to fail (see memory.c). Like
// growStack, this never starts a collection.
static bool stackRoom(VM *vm, size_t bytes) {
    if (bytes < NOX_LARGE_ALLOCATION) {
        return true;
    }

    void *probe = vm->config.reallocate(NULL, bytes, vm->config.userData);
    if (probe == NULL) {
        noxRuntimeError(vm, "memory", "%s", noxOutOfMemory);
        return false;
    }
    vm->config.reallocate(probe, 0, vm->config.userData);
    return true;
}

bool noxEnsureStack(VM *vm, int needed) {
    int used = (int)(vm->exec.stackTop - vm->exec.stack);
    if (used + needed <= vm->exec.stackCapacity) {
        return true;
    }

    if (used + needed > NOX_STACK_MAX) {
        noxRuntimeError(vm, "overflow", "Stack overflow");
        return false;
    }

    int capacity = vm->exec.stackCapacity;
    while (capacity < used + needed) {
        capacity *= 2;
    }
    if (capacity > NOX_STACK_MAX) {
        capacity = NOX_STACK_MAX;
    }

    if (!stackRoom(vm, sizeof(Value) * (size_t)capacity)) {
        return false;
    }

    // Growing moves the stack, so every pointer into it (stackTop, frame
    // slots, open upvalues) is rebased by its offset from the start.
    uintptr_t oldStack = (uintptr_t)vm->exec.stack;
    vm->exec.stack = (Value *)growStack(vm, vm->exec.stack, sizeof(Value) * vm->exec.stackCapacity, sizeof(Value) * capacity);
    vm->exec.stackCapacity = capacity;

#define REBASE(pointer) (vm->exec.stack + (((uintptr_t)(pointer) - oldStack) / sizeof(Value)))
    vm->exec.stackTop = REBASE(vm->exec.stackTop);
    for (int i = 0; i < vm->exec.frameCount; i++) {
        vm->exec.frames[i].slots = REBASE(vm->exec.frames[i].slots);
    }
    for (ObjUpvalue *upvalue = vm->exec.upvalues; upvalue != NULL; upvalue = upvalue->next) {
        upvalue->location = REBASE(upvalue->location);
    }
#undef REBASE

    return true;
}

static bool callNative(VM *vm, ObjNative *native, int argCount) {
    if (argCount < native->minArgs || (native->maxArgs >= 0 && argCount > native->maxArgs)) {
        const char *name = native->identifier->chars;
        if (native->minArgs == native->maxArgs) {
            noxRuntimeError(vm, "arity", "Expect %d argument%s to '%s' but got %d", native->minArgs, native->minArgs == 1 ? "" : "s", name, argCount);
        } else if (native->maxArgs < 0) {
            noxRuntimeError(vm, "arity", "Expect at least %d argument%s to '%s' but got %d", native->minArgs, native->minArgs == 1 ? "" : "s", name, argCount);
        } else {
            noxRuntimeError(vm, "arity", "Expect %d to %d arguments to '%s' but got %d", native->minArgs, native->maxArgs, name, argCount);
        }
        return false;
    }

    if (vm->nativeDepth >= NOX_MAX_NATIVE_DEPTH) {
        noxRuntimeError(vm, "overflow", "Too many nested native calls");
        return false;
    }

    if (!noxEnsureStack(vm, NOX_MIN_STACK)) {
        return false;
    }

    // The native's window starts at its first argument. Use offsets, not
    // pointers: the native may grow (and so move) the stack.
    int calleeSlot = (int)(vm->exec.stackTop - vm->exec.stack) - argCount - 1;
    int savedApiStart = vm->exec.apiStart;
    ObjNative *savedNative = vm->native;

    vm->exec.apiStart = calleeSlot + 1;
    vm->native = native;
    vm->nativeDepth++;
    // For stack traces: who called, and from where.
    NativeCall *call = &vm->nativeCalls[vm->nativeCallCount++];
    call->native = native;
    call->fiber = vm->fiber;
    call->frameCount = vm->exec.frameCount;

    int results = native->function(vm, argCount);

    vm->nativeCallCount--;
    vm->nativeDepth--;
    vm->native = savedNative;
    vm->exec.apiStart = savedApiStart;

    if (vm->errorState != ERROR_NONE) {
        vm->yieldPending = false;  // The error comes first.
    }
    if (vm->errorState == ERROR_PENDING) {
        if (vm->errorHasValue) {
            vm->errorHasValue = false;
            noxRaiseValue(vm, vm->errorValue, vm->errorKind);
        } else {
            noxRuntimeError(vm, vm->errorKind, "%s", vm->errorMessage);
        }
        return false;
    }
    if (vm->errorState == ERROR_RAISED) {
        // A nox_call inside the native failed and was already reported.
        return false;
    }

    Value result = results > 0 && vm->exec.stackTop > vm->exec.stack + calleeSlot + 1 ? vm->exec.stackTop[-1] : NIL_VAL;
    vm->exec.stackTop = vm->exec.stack + calleeSlot;

    if (vm->yieldPending) {
        // nox_yield: the result is what the fiber yields, and the value it
        // is resumed with will take its place as the result of this call.
        // Only the interpreter loop that runs the fiber can suspend it, so
        // the native must have been called straight from there.
        vm->yieldPending = false;
        if (vm->fiber == NULL) {
            noxRuntimeError(vm, "fiber", "Cannot yield outside of a fiber");
            return false;
        }
        if (vm->nativeDepth != vm->fiberDepth) {
            noxRuntimeError(vm, "fiber", "Cannot yield across a native call");
            return false;
        }
        *vm->exec.stackTop++ = result;
        vm->yielding = true;
        return false;  // Not an error: see handleError.
    }

    *vm->exec.stackTop++ = result;
    return true;
}

/* Globals */

// The slot of the global [name], made (undefined) if there is none yet.
int noxGlobalSlot(VM *vm, ObjString *name) {
    Value slot;
    if (noxTableGet(&vm->globals, name, &slot)) {
        return (int)AS_NUMBER(slot);
    }

    int index = vm->globalValues.count;
    noxPush(vm, OBJ_VAL(name));  // Growing the arrays may collect.
    noxWriteValueArray(vm, &vm->globalValues, UNDEFINED_VAL);
    noxWriteValueArray(vm, &vm->globalNames, OBJ_VAL(name));
    noxWriteIntArray(vm, &vm->globalConstants, 0);
    noxWriteByteArray(vm, &vm->globalAssigned, 0);
    noxWriteByteArray(vm, &vm->globalImported, 0);
    noxWriteIntArray(vm, &vm->globalDeclared, 0);
    noxTableSet(vm, &vm->globals, name, NUMBER_VAL(index));
    noxPop(vm);
    return index;
}

/* Fibers */

// Goes on with [state].
static void loadState(VM *vm, const ExecState *state) {
    vm->exec = *state;
    noxStackSwitched(vm);  // Another stack: the collector starts it afresh.
}

#define FIBER_STACK_INITIAL  32
#define FIBER_FRAMES_INITIAL 4

// Room to run in: a stack of so many slots and so many frames. (Raw
// allocations: they never collect, so a half-made fiber is safe.)
static ExecState newExecState(VM *vm, int slots, int frames) {
    ExecState state;
    memset(&state, 0, sizeof(state));
    state.stack = (Value *)growStack(vm, NULL, 0, sizeof(Value) * slots);
    state.stackTop = state.stack;
    state.stackCapacity = slots;
    state.frames = (CallFrame *)growStack(vm, NULL, 0, sizeof(CallFrame) * frames);
    state.frameCapacity = frames;
    return state;
}

ObjFiber *noxNewFiber(VM *vm, ObjClosure *closure) {
    ObjFiber *fiber = (ObjFiber *)noxAllocateObject(vm, sizeof(ObjFiber), OBJ_FIBER);
    fiber->closure = closure;
    fiber->status = FIBER_NEW;
    fiber->caller = NULL;
    fiber->scanned = 0;
    fiber->state = newExecState(vm, FIBER_STACK_INITIAL, FIBER_FRAMES_INITIAL);
    return fiber;
}

void noxFreeExecState(VM *vm, ExecState *state) {
    growStack(vm, state->stack, sizeof(Value) * state->stackCapacity, 0);
    growStack(vm, state->frames, sizeof(CallFrame) * state->frameCapacity, 0);
    growStack(vm, state->handlers, sizeof(TryHandler) * state->handlerCapacity, 0);
    memset(state, 0, sizeof(*state));
}

// Pushes a new class [name] declared by the code of [function], and has the
// VM find it by its path (serial): "module.Name" in a module, the name in a
// script.
static void declareClass(VM *vm, ObjString *name, ObjFunction *function) {
    ObjClass *klass = noxNewClass(vm, name);
    noxPush(vm, OBJ_VAL(klass));
    if (function->inModule) {
        ObjString *module = function->module;
        int length = module->length + 1 + name->length;
        char *chars = ALLOCATE_ARRAY(vm, char, length + 1);
        memcpy(chars, module->chars, (size_t)module->length);
        chars[module->length] = '.';
        memcpy(chars + module->length + 1, name->chars, (size_t)name->length);
        chars[length] = '\0';
        klass->path = noxTakeString(vm, chars, length);
    }
    noxBarrierObject(vm, klass->path);
    noxBarrierObject(vm, klass);
    noxTableSet(vm, &vm->classes, klass->path, OBJ_VAL(klass));
}

// `a .. b` for two plain maps, which stay on the stack meanwhile: a new map
// with the keys of both, in order, the value of [b] where both have a key.
// NULL after raising an error.
static ObjMap *concatMaps(VM *vm, ObjMap *a, ObjMap *b) {
    ObjMap *result = noxNewMap(vm);
    noxPush(vm, OBJ_VAL(result));  // Growing the map may collect.
    ObjMap *sources[2] = {a, b};
    for (int i = 0; i < 2; i++) {
        int position = 0;
        Value key, value;
        while (noxMapNext(sources[i], &position, &key, &value)) {
            if (result->entryCount == result->entryCapacity && !noxMapRoom(vm, result)) {
                noxPop(vm);
                noxRuntimeError(vm, "memory", "%s", noxOutOfMemory);
                return NULL;
            }
            noxMapSet(vm, result, key, value);
        }
    }
    noxPop(vm);
    return result;
}

// `a .. b` for two lists, which stay on the stack meanwhile: a new list
// with the items of both. NULL after raising an error.
static ObjList *concatLists(VM *vm, ObjList *a, ObjList *b) {
    int countA = a->items.count;
    int countB = b->items.count;
    if ((int64_t)countA + countB > INT_MAX) {
        noxRuntimeError(vm, "overflow", "Resulting list too large");
        return NULL;
    }
    if (!noxCanAllocate(vm, sizeof(ObjList) + (size_t)(countA + countB) * sizeof(Value))) {
        noxRuntimeError(vm, "memory", "%s", noxOutOfMemory);
        return NULL;
    }
    ObjList *result = noxNewList(vm);
    noxPush(vm, OBJ_VAL(result));  // Growing the list may collect.
    if (!noxValueArrayRoom(vm, &result->items, countA + countB)) {
        noxPop(vm);
        noxRuntimeError(vm, "memory", "%s", noxOutOfMemory);
        return NULL;
    }
    for (int i = 0; i < countA; i++) {
        noxWriteValueArray(vm, &result->items, a->items.values[i]);
    }
    for (int i = 0; i < countB; i++) {
        noxWriteValueArray(vm, &result->items, b->items.values[i]);
    }
    noxPop(vm);
    return result;
}

static NoxResult run(VM *vm, int baseFrame);
static NoxResult runLoop(VM *vm, int baseFrame);
static bool callValue(VM *vm, Value callee, int argCount);
static bool construct(VM *vm, ObjClass *klass, int argCount);
static void closeUpvalues(VM *vm, Value *last);

// What run() returns when the fiber it runs yields.
#define RUN_YIELD ((NoxResult)100)

// Resumes [fiber] with the callee and its arguments (at most one: the value
// of the yield it stopped at, or the argument of its function) on the stack.
// Runs it, on its own stack, until it yields, returns or fails; then the
// yielded or returned value replaces callee and argument. A failure is raised
// in the resumer, like the failure of any call.
static bool resumeFiber(VM *vm, ObjFiber *fiber, int argCount) {
    if (fiber->status == FIBER_DONE) {
        noxRuntimeError(vm, "fiber", "Cannot resume a finished fiber");
        return false;
    }
    if (fiber->status == FIBER_RUNNING) {
        noxRuntimeError(vm, "fiber", "Cannot resume a running fiber");
        return false;
    }
    if (argCount > 1) {
        noxRuntimeError(vm, "arity", "Expect at most 1 argument to resume a fiber but got %d", argCount);
        return false;
    }
    if (vm->nativeDepth >= NOX_MAX_NATIVE_DEPTH) {
        noxRuntimeError(vm, "overflow", "Too many nested native calls");
        return false;
    }

    Value argument = argCount == 1 ? vm->exec.stackTop[-1] : NIL_VAL;
    vm->exec.stackTop -= argCount + 1;  // The fiber stays reachable as the callee's value is still in it.

    ExecState *callerState = vm->fiber != NULL ? &vm->fiber->state : &vm->mainState;
    *callerState = vm->exec;
    int savedOuterHandlers = vm->outerHandlers;
    vm->outerHandlers += callerState->handlerCount;

    // A fiber's saved state is part of the fiber object: the collector may
    // have looked at it before this stack was put there.
    if (vm->fiber != NULL) {
        vm->fiber->scanned = 0;
        noxRegray(vm, (Obj *)vm->fiber);
        noxBarrierObject(vm, vm->fiber);
    }
    fiber->caller = vm->fiber;
    fiber->status = FIBER_RUNNING;
    vm->fiber = fiber;
    loadState(vm, &fiber->state);
    vm->nativeDepth++;  // Resuming nests a run() on the C stack.
    int savedFiberDepth = vm->fiberDepth;
    vm->fiberDepth = vm->nativeDepth;

    bool started = true;
    if (fiber->state.frameCount == 0) {
        // First resume: call the fiber's function, with the argument if it
        // takes one. (The stack has room: fibers start with a few slots.)
        ObjClosure *closure = fiber->closure;
        *vm->exec.stackTop++ = OBJ_VAL(closure);
        // (Resumed with nothing, a parameter takes its default value.)
        int arity = closure->function->arity;
        if (arity == 1 && argCount == 0 && closure->function->defaults == 1) {
            arity = 0;
        }
        if (arity == 1) {
            *vm->exec.stackTop++ = argument;
        }
        started = callValue(vm, OBJ_VAL(closure), arity);
    } else {
        *vm->exec.stackTop++ = argument;  // The value of the yield expression.
    }

    NoxResult result = started ? run(vm, 0) : NOX_RUNTIME_ERROR;
    Value value = NIL_VAL;
    if (result == RUN_YIELD) {
        value = *--vm->exec.stackTop;
        fiber->status = FIBER_SUSPENDED;
    } else if (result == NOX_OK) {
        value = *--vm->exec.stackTop;
        fiber->status = FIBER_DONE;
    } else {
        // Failed: close what it captured, so its stack can be dropped.
        closeUpvalues(vm, vm->exec.stack);
        vm->exec.frameCount = 0;
        vm->exec.stackTop = vm->exec.stack;
        vm->exec.handlerCount = 0;
        fiber->status = FIBER_DONE;
    }

    vm->nativeDepth--;
    vm->fiberDepth = savedFiberDepth;
    fiber->state = vm->exec;
    fiber->scanned = 0;
    noxRegray(vm, (Obj *)fiber);
    vm->fiber = fiber->caller;
    fiber->caller = NULL;
    vm->outerHandlers = savedOuterHandlers;
    loadState(vm, callerState);

    if (result != NOX_OK && result != RUN_YIELD) {
        return false;
    }

    // There is room: the callee and its argument were popped.
    *vm->exec.stackTop++ = value;
    return true;
}

// Pushes [count] arguments a call left out, for the function to give
// their default values to (OP_JUMP_IF_GIVEN).
static bool leaveOut(VM *vm, int count) {
    if (!noxEnsureStack(vm, count)) {
        return false;
    }
    while (count-- > 0) {
        *vm->exec.stackTop++ = UNDEFINED_VAL;
    }
    return true;
}

// Calling a class makes an object of it: with the class and the arguments
// on the stack, the new object takes the place of the class, and frames are
// set up to run the class's field initializers and then its `init` with the
// arguments. `init` returns the object, so that is the value of the call.
static bool construct(VM *vm, ObjClass *klass, int argCount) {
    int expected = klass->init != NULL ? klass->init->function->arity - 1 : 0;
    int least = expected - (klass->init != NULL ? klass->init->function->defaults : 0);
    if (argCount < least || argCount > expected) {
        if (least == expected) {
            noxRuntimeError(vm, "arity", "Expect %d argument%s to make %s but got %d", expected, expected == 1 ? "" : "s", klass->name->chars, argCount);
        } else {
            noxRuntimeError(vm, "arity", "Expect %d to %d arguments to make %s but got %d", least, expected, klass->name->chars, argCount);
        }
        return false;
    }
    if (argCount < expected && !leaveOut(vm, expected - argCount)) {
        return false;
    }
    argCount = expected;

    // The class stays reachable through the object.
    ObjMap *object = noxNewObject(vm, klass);
    vm->exec.stackTop[-argCount - 1] = OBJ_VAL(object);

    if (klass->init != NULL) {
        // The object is also the first argument of init.
        if (vm->exec.stackTop - vm->exec.stack >= vm->exec.stackCapacity && !noxEnsureStack(vm, 1)) {
            return false;
        }
        Value *first = vm->exec.stackTop - argCount;
        memmove(first + 1, first, sizeof(Value) * (size_t)argCount);
        *first = OBJ_VAL(object);
        vm->exec.stackTop++;
        // The arity was checked above; with a free frame and room on the
        // stack, the usual case, the frame is set up right here.
        ObjClosure *init = klass->init;
        if (vm->exec.frameCount < vm->exec.frameCapacity &&
            (vm->exec.stackTop - vm->exec.stack) + init->function->maxSlots + NOX_FRAME_SLACK <= vm->exec.stackCapacity) {
            CallFrame *frame = &vm->exec.frames[vm->exec.frameCount++];
            frame->closure = init;
            frame->ip = init->function->chunk.code.values;
            frame->slots = vm->exec.stackTop - argCount - 2;
            frame->module = NULL;
        } else if (!callValue(vm, OBJ_VAL(init), argCount + 1)) {
            return false;
        }
    }

    // On top of that, to run first: the initializers, the last one deepest.
    for (int i = klass->initializers.count - 1; i >= 0; i--) {
        if (!noxEnsureStack(vm, 2)) {
            return false;
        }
        *vm->exec.stackTop++ = klass->initializers.values[i];
        *vm->exec.stackTop++ = OBJ_VAL(object);
        if (!callValue(vm, klass->initializers.values[i], 1)) {
            return false;
        }
    }
    return true;
}

// The functions a class may define for operators, by the names they are
// stored under in the class.
typedef enum {
    OPERATOR_ADD,
    OPERATOR_SUBTRACT,
    OPERATOR_MULTIPLY,
    OPERATOR_DIVIDE,
    OPERATOR_NEGATE,
    OPERATOR_EQUAL,
    OPERATOR_LESS,
    OPERATOR_LESS_EQUAL
} Operator;

static const char *const operatorNames[] = {"+", "-", "*", "/", NOX_UNARY_MINUS, "==", "<", "<="};

// Where the operator functions of [value] are: the class of an object or
// the shared fields of a userdata, with the name of the type for errors.
// NULL for a value that has no such place.
static ObjMap *operatorHome(VM *vm, Value value, const char **name) {
    if (IS_MAP(value) && AS_MAP(value)->kind == MAP_OBJECT) {
        ObjClass *klass = noxClassOf(AS_MAP(value));
        *name = klass->name->chars;
        return &klass->map;
    }
    if (IS_USERDATA(value)) {
        UserdataType *type = noxFindUserdataType(vm, AS_USERDATA(value)->tag);
        *name = AS_USERDATA(value)->tag;
        return type != NULL ? type->fields : NULL;
    }
    return NULL;
}

// Finds the function [home] gives [op]. A name no type uses is not among
// the interned strings at all.
static bool findOperator(VM *vm, ObjMap *home, Operator op, Value *function) {
    const char *name = operatorNames[op];
    int length = (int)strlen(name);
    ObjString *key = noxStringSetFind(&vm->strings, name, length, noxHashChars(name, length));
    return key != NULL && noxMapLookup(home, OBJ_VAL(key), function);
}

// Looks for the function the type of an operand gives [op], with the
// operands on top of the stack (or the left one there and the right one in
// [constant]). The type is the class of an object or the shared fields of a
// userdata, and the operand asked is the left one; the right one if
// [swapped], which is how `a > b` becomes `b < a`. A number on the left of
// `+`, `-`, `*` or `/` has nothing to say, so there the right operand is
// asked: `2 * v` calls the function of `v` with the operands as written.
// When found, the function is put below its arguments, ready to be called,
// and the result is 1. The result is 0 if the operand has no such type (or
// no `==`, which has a meaning without one), and -1 after raising an error.
static int prepareOperator(VM *vm, Operator op, int argCount, const Value *constant, bool swapped) {
    Value receiver = constant != NULL || swapped ? vm->exec.stackTop[-1] : vm->exec.stackTop[-argCount];
    const char *typeName = NULL;
    ObjMap *home = operatorHome(vm, receiver, &typeName);
    if (home == NULL && op <= OPERATOR_DIVIDE && constant == NULL && IS_NUMBER(receiver)) {
        home = operatorHome(vm, vm->exec.stackTop[-1], &typeName);
    }
    if (home == NULL) {
        return 0;
    }

    // An equality function is only asked about another value of its kind:
    // an object about an object, a userdata about one of its own tag.
    if (op == OPERATOR_EQUAL) {
        Value other = vm->exec.stackTop[-1];
        bool alike = IS_USERDATA(receiver)
                         ? IS_USERDATA(other) && strcmp(AS_USERDATA(other)->tag, AS_USERDATA(receiver)->tag) == 0
                         : IS_MAP(other) && AS_MAP(other)->kind == MAP_OBJECT;
        if (!alike) {
            return 0;
        }
    }

    Value function;
    if (!findOperator(vm, home, op, &function)) {
        if (op == OPERATOR_EQUAL) {
            return 0;
        }
        if (op == OPERATOR_NEGATE) {
            noxRuntimeError(vm, "type", "%s has no operator '-' of one operand", typeName);
        } else {
            noxRuntimeError(vm, "type", "%s has no operator '%s'", typeName, operatorNames[op]);
        }
        return -1;
    }

    // A call like any other: it counts toward the step limit, or operators
    // that call one another (`==` asking `!=`) would run on past it.
    if (--vm->poll <= 0 && !pollSignals(vm)) {
        return -1;
    }
    if (!noxEnsureStack(vm, 2)) {
        return -1;
    }
    if (constant != NULL) {
        *vm->exec.stackTop++ = *constant;
    } else if (swapped) {
        Value right = vm->exec.stackTop[-1];
        vm->exec.stackTop[-1] = vm->exec.stackTop[-2];
        vm->exec.stackTop[-2] = right;
    }
    Value *first = vm->exec.stackTop - argCount;
    memmove(first + 1, first, sizeof(Value) * (size_t)argCount);
    *first = function;
    vm->exec.stackTop++;
    return 1;
}

// Like callOperator below, but the function has returned when this does, so
// its result can be looked at. Asked from the running loop, the call nests
// like a native one.
static int runOperator(VM *vm, Operator op, int argCount) {
    if (vm->nativeDepth >= NOX_MAX_NATIVE_DEPTH) {
        noxRuntimeError(vm, "overflow", "Too many nested native calls");
        return -1;
    }
    int found = prepareOperator(vm, op, argCount, NULL, false);
    if (found > 0) {
        vm->nativeDepth++;
        NoxResult result = noxCall(vm, argCount);
        vm->nativeDepth--;
        if (result != NOX_OK) {
            return -1;
        }
    }
    return found;
}

// Asks the type of [a] an ordering or equality question about [b] and waits
// for the answer: 1 for yes, 0 for no, -1 after an error, and -2 if the
// type has nothing to say ([a] has no operators, or no `==`).
static int askOperator(VM *vm, Operator op, Value a, Value b) {
    const char *typeName = NULL;
    if (!IS_OBJ(a) || operatorHome(vm, a, &typeName) == NULL) {
        return -2;
    }
    if (!noxEnsureStack(vm, 2)) {
        return -1;
    }
    *vm->exec.stackTop++ = a;
    *vm->exec.stackTop++ = b;
    int found = runOperator(vm, op, 2);
    if (found < 0) {
        return -1;
    }
    if (found == 0) {
        vm->exec.stackTop -= 2;
        return -2;
    }
    return noxValueFalsey(*--vm->exec.stackTop) ? 0 : 1;
}

int noxEqualValues(VM *vm, Value a, Value b) {
    if (noxValuesEqual(a, b)) {
        return 1;
    }
    int answer = askOperator(vm, OPERATOR_EQUAL, a, b);
    return answer == -2 ? 0 : answer;
}

int noxLessValues(VM *vm, Value a, Value b) {
    return askOperator(vm, OPERATOR_LESS, a, b);
}

int noxFindInList(VM *vm, ObjList *list, Value value, int start) {
    // The list may change under a function that compares, so nothing of it
    // is kept across a call.
    for (int i = start; i < list->items.count; i++) {
        int equal = noxEqualValues(vm, value, list->items.values[i]);
        if (equal < 0) {
            return -2;
        }
        if (equal > 0) {
            return i;
        }
    }
    return -1;
}

// `a <= b` for a type that defines `<` but not `<=`: `a < b or a == b`,
// asked of the same operand `<=` would have been. The answer takes the
// place of the operands. The result is 1 when answered, 0 when this is not
// such a type, and -1 after an error.
static int deriveLessEqual(VM *vm, const Value *constant, bool swapped) {
    Value left = constant != NULL ? vm->exec.stackTop[-1] : swapped ? vm->exec.stackTop[-1] : vm->exec.stackTop[-2];
    Value right = constant != NULL ? *constant : swapped ? vm->exec.stackTop[-2] : vm->exec.stackTop[-1];
    const char *typeName = NULL;
    ObjMap *home = IS_OBJ(left) ? operatorHome(vm, left, &typeName) : NULL;
    Value function;
    if (home == NULL || findOperator(vm, home, OPERATOR_LESS_EQUAL, &function) || !findOperator(vm, home, OPERATOR_LESS, &function)) {
        return 0;
    }

    // The operands stay on the stack meanwhile, which keeps them alive.
    int answer = askOperator(vm, OPERATOR_LESS, left, right);
    if (answer == 0) {
        answer = noxEqualValues(vm, left, right);
    }
    if (answer < 0) {
        return -1;
    }
    if (constant == NULL) {
        vm->exec.stackTop--;
    }
    vm->exec.stackTop[-1] = BOOL_VAL(answer == 1);
    return 1;
}

// Calls the operator function of an object's class, if there is one, as a
// frame for the running loop to go on with: its result takes the place of
// the operands. The result is that of prepareOperator.
static int callOperator(VM *vm, Operator op, int argCount, const Value *constant, bool swapped) {
    if (op == OPERATOR_LESS_EQUAL) {
        int derived = deriveLessEqual(vm, constant, swapped);
        if (derived != 0) {
            return derived;
        }
    }
    int found = prepareOperator(vm, op, argCount, constant, swapped);
    if (found > 0 && !callValue(vm, vm->exec.stackTop[-argCount - 1], argCount)) {
        return -1;
    }
    return found;
}

static bool callValue(VM *vm, Value callee, int argCount) {
    if (IS_OBJ(callee)) {
        switch (OBJ_TYPE(callee)) {
            case OBJ_NATIVE: {
                return callNative(vm, AS_NATIVE(callee), argCount);
            }
            case OBJ_FIBER: {
                return resumeFiber(vm, AS_FIBER(callee), argCount);
            }
            case OBJ_CLOSURE: {
                ObjClosure *closure = AS_CLOSURE(callee);

                if (argCount < closure->function->arity && argCount >= closure->function->arity - closure->function->defaults) {
                    // The parameters left out take their default values.
                    if (!leaveOut(vm, closure->function->arity - argCount)) {
                        return false;
                    }
                    argCount = closure->function->arity;
                } else if (argCount != closure->function->arity && closure->function->defaults > 0) {
                    ObjFunction *function = closure->function;
                    noxRuntimeError(vm, "arity", "Expect %d to %d arguments to '%s' but got %d", function->arity - function->defaults, function->arity,
                                 function->identifier->chars, argCount);
                    return false;
                } else if (argCount != closure->function->arity) {
                    // A function of a class called with a dot is one short:
                    // say what the arrow is for.
                    ObjFunction *function = closure->function;
                    ObjString *first = function->arity > 0 ? noxLocalName(&function->chunk, 1, 0) : NULL;
                    bool selfMissing = argCount == function->arity - 1 && first != NULL && strcmp(first->chars, "self") == 0;
                    const char *hint = selfMissing ? " ('self' is one of them: '->' passes it)" : "";
                    if (strcmp(function->identifier->chars, "anonymous") == 0) {
                        noxRuntimeError(vm, "arity", "Expect %d argument%s but got %d%s", function->arity, function->arity == 1 ? "" : "s", argCount, hint);
                    } else {
                        noxRuntimeError(vm, "arity", "Expect %d argument%s to '%s' but got %d%s", function->arity, function->arity == 1 ? "" : "s", function->identifier->chars, argCount, hint);
                    }
                    return false;
                }

                if (vm->exec.frameCount == NOX_FRAMES_MAX) {
                    noxRuntimeError(vm, "overflow", "Too many nested calls");
                    return false;
                }

                if (vm->exec.frameCount == vm->exec.frameCapacity) {
                    int capacity = vm->exec.frameCapacity * 2;
                    if (!stackRoom(vm, sizeof(CallFrame) * (size_t)capacity)) {
                        return false;
                    }
                    vm->exec.frames = (CallFrame *)growStack(vm, vm->exec.frames, sizeof(CallFrame) * vm->exec.frameCapacity, sizeof(CallFrame) * capacity);
                    vm->exec.frameCapacity = capacity;
                }

                // The callee and its arguments are already on the stack.
                if (!noxEnsureStack(vm, closure->function->maxSlots - (argCount + 1) + NOX_FRAME_SLACK)) {
                    return false;
                }

                CallFrame *frame = &vm->exec.frames[vm->exec.frameCount++];
                frame->closure = closure;
                frame->ip = closure->function->chunk.code.values;

                frame->slots = vm->exec.stackTop - argCount - 1;
                frame->module = NULL;
                return true;
            }

            case OBJ_MAP: {
                if (AS_MAP(callee)->kind == MAP_CLASS) {
                    return construct(vm, AS_CLASS(callee), argCount);
                }
                break;
            }

            default: {
                // Do nothing.
                ;
            }
        }
    }

    noxRuntimeError(vm, "type", "Can only call functions and fibers (got %s)", noxDescribeType(callee));
    return false;
}

static ObjUpvalue *captureUpvalue(VM *vm, Value *local) {
    // The link to change: the head of the list or the next of an upvalue.
    ObjUpvalue **link = &vm->exec.upvalues;
    while (*link != NULL && (*link)->location > local) {
        link = &(*link)->next;
    }

    if (*link != NULL && (*link)->location == local) {
        return *link;
    }

    ObjUpvalue *createdUpvalue = noxNewUpvalue(vm, local);
    createdUpvalue->next = *link;
    *link = createdUpvalue;
    return createdUpvalue;
}

static void closeUpvalues(VM *vm, Value *last) {
    while (vm->exec.upvalues != NULL && vm->exec.upvalues->location >= last) {
        ObjUpvalue *upvalue = vm->exec.upvalues;
        upvalue->closed = *upvalue->location;
        noxBarrier(vm, upvalue->closed);
        upvalue->location = &upvalue->closed;
        upvalue->fiber = NULL;
        vm->exec.upvalues = upvalue->next;
    }
}

void noxInitVM(VM *vm, const NoxConfig *config) {
    vm->config = *config;

    // Every field the garbage collector looks at must be valid before the
    // first allocation, since any allocation may start a collection.
    vm->poolBlocks = NULL;
    noxFreePools(vm);  // No blocks yet: this only sets the pools up.
    vm->compiler = NULL;
    vm->check = NULL;
    vm->checkFields = NULL;
    vm->checkFieldCount = 0;
    vm->checkFieldCapacity = 0;
    vm->profile = NULL;
    vm->debugger = NULL;
    vm->errorOffset = -1;
    vm->errorLength = 0;
    vm->objects = NULL;
    vm->bytesAllocated = 0;
    vm->nextGC = NOX_GC_MIN_HEAP;
    vm->gcState = GC_PAUSE;
    vm->gcWhite = GC_WHITE0;
    vm->sweepCursor = NULL;
    vm->gcDebt = 0;
    vm->gcWork = 0;
    vm->gcLive = 0;
    vm->gcPause = NOX_GC_PAUSE;
    vm->gcStepMultiplier = NOX_GC_STEP_MULTIPLIER;
    vm->gcStopped = false;
    vm->gcRunning = false;
    vm->gcVerifying = 0;
#ifdef NOX_STRESS_GC
    vm->gcHeapIndex = NULL;
    vm->gcHeapCount = 0;
    vm->gcHeapTurn = 0;
#endif
    vm->gcChunked = true;
    vm->gcFinishTries = 0;
    vm->gcCleanFrames = 0;
    vm->gcFramesMarked = 0;
    vm->gcSlotsMarked = 0;
    vm->runBase = 0;
    vm->returnStop = 0;
#ifdef NOX_GC_TRACE
    memset(&vm->gcTrace, 0, sizeof(vm->gcTrace));
#endif
    vm->grayStack = NULL;
    vm->grayCount = 0;
    vm->grayCapacity = 0;
    vm->handles = NULL;

    vm->native = NULL;
    vm->nativeDepth = 0;
    vm->nativeCallCount = 0;
    vm->errorState = ERROR_NONE;
    vm->errorMessage[0] = '\0';
    vm->errorValue = NIL_VAL;
    vm->errorHasValue = false;
    vm->errorKind[0] = '\0';
    for (int i = 0; i < NOX_ERROR_ROOTS; i++) {
        vm->errorRoots[i] = NIL_VAL;
    }
    vm->fiber = NULL;
    vm->outerHandlers = 0;
    vm->randomState = 0x9e3779b97f4a7c15ULL;
    vm->lastError = NIL_VAL;
    vm->reporting = false;
    vm->report = NULL;
    vm->uncatchable = false;
    vm->yieldPending = false;
    vm->yielding = false;
    vm->fiberDepth = 0;
    vm->interrupted = 0;
    vm->heapExceeded = false;
    vm->memoryFailed = false;
    vm->userdataTypes = NULL;
    vm->userdataTypeCount = 0;
    vm->userdataTypeCapacity = 0;
    vm->stepLimit = 0;
    vm->stepsLeft = 0;
    vm->poll = NOX_POLL_INTERVAL;

    memset(&vm->exec, 0, sizeof(vm->exec));
    vm->hook = NULL;
    vm->hookMask = 0;
    vm->inHook = false;
    vm->debugMarks = false;

    noxInitTable(&vm->globals);
    noxInitValueArray(&vm->globalValues);
    noxInitValueArray(&vm->globalNames);
    noxInitIntArray(&vm->globalConstants);
    noxInitByteArray(&vm->globalAssigned);
    noxInitByteArray(&vm->globalImported);
    noxInitIntArray(&vm->globalDeclared);
    vm->compilations = 0;
    noxInitStringSet(&vm->strings);
    noxInitTable(&vm->modules);
    noxInitTable(&vm->classes);
    for (int i = 0; i < NOX_TYPE_METHODS; i++) {
        vm->typeMethods[i] = NULL;
    }

    vm->exec = newExecState(vm, NOX_STACK_INITIAL, NOX_FRAMES_INITIAL);
}

void noxPush(VM *vm, Value value) {
    if (noxEnsureStack(vm, 1)) {
        *vm->exec.stackTop++ = value;
    }
}

Value noxPop(VM *vm) {
    return *(--vm->exec.stackTop);
}

void noxFreeVM(VM *vm) {
    vm->gcStopped = true;
    noxFreeProfile(vm);
    noxFreeDebugger(vm);
    noxFreeReport(vm);
#ifdef NOX_GC_TRACE
    noxTraceReport(vm);
#endif
    while (vm->handles != NULL) {
        NoxHandle *next = vm->handles->next;
        noxRawReallocate(vm, vm->handles, 0);
        vm->handles = next;
    }

    noxFreeExecState(vm, &vm->exec);

    noxFreeTable(vm, &vm->globals);
    noxFreeValueArray(vm, &vm->globalValues);
    noxFreeValueArray(vm, &vm->globalNames);
    noxFreeIntArray(vm, &vm->globalConstants);
    noxFreeByteArray(vm, &vm->globalAssigned);
    noxFreeByteArray(vm, &vm->globalImported);
    noxFreeIntArray(vm, &vm->globalDeclared);
    noxFreeStringSet(vm, &vm->strings);
    noxFreeTable(vm, &vm->modules);
    noxFreeTable(vm, &vm->classes);

    Obj *objects = vm->objects;
    while (objects != NULL) {
        Obj *next = objects->next;
        noxFreeObject(vm, objects);
        objects = next;
    }

    noxRawReallocate(vm, vm->grayStack, 0);
    FREE_ARRAY(vm, UserdataType, vm->userdataTypes, vm->userdataTypeCapacity);
    noxCheckFree(vm);
    noxFreePools(vm);
    noxReleaseReserve(vm);
}

// Run until the frame count drops back to [baseFrame].

// The bitwise operators work on 32-bit unsigned integers: a number is
// truncated toward zero and wrapped modulo 2^32, so -1 is 0xffffffff. NaN
// and the infinities count as 0.
static inline uint32_t toUint32(Number number) {
    if (number >= 0 && number < 4294967296.0) {
        return (uint32_t)number;
    }
    if (number - number != 0) {
        return 0;
    }
    number = fmod(trunc(number), 4294967296.0);
    if (number < 0) {
        number += 4294967296.0;
    }
    return (uint32_t)number;
}

// Shifts left by [count] bits, or right when it is negative. Bits shifted
// out are lost and zeros come in, so 32 or more leaves nothing.
static inline uint32_t shiftBits(uint32_t bits, Number count) {
    if (count - count != 0) {
        return 0;
    }
    count = trunc(count);
    if (count <= -32 || count >= 32) {
        return 0;
    }
    return count >= 0 ? bits << (int)count : bits >> (int)-count;
}

// The entry of [key] in a map small enough to have no index, found by
// comparing bits alone, or NULL if that fails (the general lookup then
// decides). Bits match only for equal keys; a nil key can match nothing
// but a deleted entry, whose value is nil as well.
static inline MapEntry *smallMapFind(ObjMap *map, Value key) {
#if NOX_NAN_BOXING
    if (map->index == NULL) {
        MapEntry *entry = map->entries;
        MapEntry *end = entry + map->entryCount;
        for (; entry < end; entry++) {
            if (entry->key == key) {
                return entry;
            }
        }
    }
#else
    (void)map;
    (void)key;
#endif
    return NULL;
}

// Reading a field of a userdata: the userdata and the key are the top two
// values of the stack and are replaced by the result. The fields of the
// type come first; what they do not have is asked of the type's get
// function. False if that raised an error. [depth] is how many instructions
// after the one that made the userdata the failing one is, for the message.
static bool userdataGet(VM *vm, int depth) {
    Value object = vm->exec.stackTop[-2];
    Value key = vm->exec.stackTop[-1];
    UserdataType *type = noxFindUserdataType(vm, AS_USERDATA(object)->tag);
    if (type == NULL || (type->fields == NULL && type->get == NULL)) {
        noxOperandError(vm, "This userdata has no fields", object, depth, NULL);
        return false;
    }

    Value result = NIL_VAL;
    if (type->fields != NULL && noxMapLookup(type->fields, key, &result)) {
        vm->exec.stackTop -= 1;
        vm->exec.stackTop[-1] = result;
        return true;
    }
    if (type->get == NULL) {
        vm->exec.stackTop -= 1;
        vm->exec.stackTop[-1] = NIL_VAL;
        return true;
    }

    // get(userdata, key): slide the two up to make room for the function.
    ObjNative *get = type->get;
    if (!noxEnsureStack(vm, 1)) {
        return false;
    }
    vm->exec.stackTop[0] = vm->exec.stackTop[-1];
    vm->exec.stackTop[-1] = vm->exec.stackTop[-2];
    vm->exec.stackTop[-2] = OBJ_VAL(get);
    vm->exec.stackTop++;
    return callNative(vm, get, 2);  // Leaves its result in their place.
}

// Assigning to a field of a userdata: the userdata, the key and the value
// are the top three values of the stack and are replaced by the value, as
// by any assignment. It is up to the type's set function; without one the
// fields cannot be assigned. False if an error was raised.
static bool userdataSet(VM *vm, int depth) {
    Value object = vm->exec.stackTop[-3];
    UserdataType *type = noxFindUserdataType(vm, AS_USERDATA(object)->tag);
    if (type == NULL || type->set == NULL) {
        noxOperandError(vm, "The fields of this userdata cannot be assigned", object, depth, NULL);
        return false;
    }

    // value, then set(userdata, key, value): the copy underneath keeps the
    // value alive to be the result.
    ObjNative *set = type->set;
    if (!noxEnsureStack(vm, 2)) {
        return false;
    }
    Value key = vm->exec.stackTop[-2];
    Value value = vm->exec.stackTop[-1];
    vm->exec.stackTop[-3] = value;
    vm->exec.stackTop[-2] = OBJ_VAL(set);
    vm->exec.stackTop[-1] = object;
    vm->exec.stackTop[0] = key;
    vm->exec.stackTop[1] = value;
    vm->exec.stackTop += 2;
    if (!callNative(vm, set, 3)) {
        return false;
    }
    vm->exec.stackTop--;  // What set returned; the value is left.
    return true;
}

// Computed gotos are a GCC/Clang extension; debug builds trace every
// instruction from the loop head, so they use the plain switch.
#ifndef NOX_COMPUTED_GOTO
    #if defined(__GNUC__) && !defined(DEBUG_TRACE_EXECUTION) && !defined(DEBUG_PRINT_STACK)
        #define NOX_COMPUTED_GOTO 1
    #else
        #define NOX_COMPUTED_GOTO 0
    #endif
#endif

#if NOX_COMPUTED_GOTO
    #pragma GCC diagnostic push
    #pragma GCC diagnostic ignored "-Wpedantic"
#endif

static NoxResult runLoop(VM *vm, int baseFrame) {
// In a test build every push checks that there is room (the compiler's
// maxSlots and the VM's growing of the stack promise it) and every pop and
// peek that it stays within the running frame.
#define PUSH(value)     (NOX_ASSERT(vm->exec.stackTop < vm->exec.stack + vm->exec.stackCapacity), *vm->exec.stackTop++ = value)
#define POP()           (NOX_ASSERT(vm->exec.stackTop > slots), *(--vm->exec.stackTop))
#define DROP()          (NOX_ASSERT(vm->exec.stackTop > slots), vm->exec.stackTop--)
#define PEEK1()         (NOX_ASSERT(vm->exec.stackTop - 1 >= slots), *(vm->exec.stackTop - 1))
#define PEEK2()         (NOX_ASSERT(vm->exec.stackTop - 2 >= slots), *(vm->exec.stackTop - 2))
#define PEEKN(n)        (NOX_ASSERT(vm->exec.stackTop - 1 - (n) >= slots), *(vm->exec.stackTop - 1 - (n)))
#define READ_BYTE()     (*ip++)
#define READ_SHORT()    (ip += 2, (uint16_t)((ip[-2] << 8) | ip[-1]))
#define READ_CONSTANT() (frame->closure->function->chunk.constants.values[READ_SHORT()])
#define READ_STRING()   AS_STRING(READ_CONSTANT())

#if NOX_COMPUTED_GOTO
    // Each instruction jumps straight to the next one's code, which lets the
    // CPU predict every jump separately (GCC and Clang extension).
    static void *dispatchTable[] = {
#define X(name, effect, operands) &&op_##name,
        NOX_OPCODES(X)
#undef X
    };
    #define CASE(op)   case op: op_##op:
    #define DISPATCH() goto *dispatchTable[READ_BYTE()]
#else
    #define CASE(op)   case op:
    #define DISPATCH() break
#endif

// The running frame's ip and slots live in locals (registers, ideally).
// Write ip back before anything that may look at it: an error's stack
// trace, a call, a fiber switch. Reload both whenever the frame changes or
// the stack may have moved (calls can grow it).
#define SYNC_IP()    (frame->ip = ip)

// Whether [key] names a private member of [map], an object or a class.
#define IS_HIDDEN(map, key) (((map)->kind == MAP_CLASS || (map)->kind == MAP_OBJECT) && IS_STRING(key) && AS_STRING(key)->isPrivate)

// Whether an object value may have operator functions: an object of a
// class or a userdata.
#define HAS_OPERATORS(value) (OBJ_TYPE(value) == OBJ_MAP ? AS_MAP(value)->kind == MAP_OBJECT : OBJ_TYPE(value) == OBJ_USERDATA)

// Hands a failed operator to the class of its operand, if that is an object
// whose class defines it. Falls through when it is not one.
#define OPERATOR(op, argCount, constant, swapped)                              \
    {                                                                          \
        SYNC_IP();                                                             \
        int found = callOperator(vm, op, argCount, constant, swapped);         \
        if (found > 0) {                                                       \
            LOAD_FRAME();                                                      \
            DISPATCH();                                                        \
        }                                                                      \
        if (found < 0) {                                                       \
            goto handleError;                                                  \
        }                                                                      \
    }
#define LOAD_FRAME()                                \
    do {                                            \
        frame = &vm->exec.frames[vm->exec.frameCount - 1];    \
        ip = frame->ip;                             \
        slots = frame->slots;                       \
    } while (false)

    CallFrame *frame;
    uint8_t *ip;
    Value *slots;
    // 1 while a fused field instruction borrows the code of the general
    // one: the key was not pushed by an instruction of its own.
    int fused = 0;
    LOAD_FRAME();

dispatch:
    for (;;) {
#ifdef DEBUG_PRINT_STACK
        noxPrintStack(vm);
#endif
#ifdef DEBUG_TRACE_EXECUTION
        noxDisassembleInstruction(vm, &frame->closure->function->chunk, (int)(ip - frame->closure->function->chunk.code.values));
#endif

        switch (READ_BYTE()) {
            CASE(OP_CONSTANT) {
                PUSH(READ_CONSTANT());
                DISPATCH();
            }
            CASE(OP_NIL) {
                PUSH(NIL_VAL);
                DISPATCH();
            }
            CASE(OP_TRUE) {
                PUSH(BOOL_VAL(true));
                DISPATCH();
            }
            CASE(OP_FALSE) {
                PUSH(BOOL_VAL(false));
                DISPATCH();
            }
            CASE(OP_POP) {
                DROP();
                DISPATCH();
            }
            CASE(OP_GET_LOCAL) {
                PUSH(slots[READ_BYTE()]);
                DISPATCH();
            }
            CASE(OP_SET_LOCAL) {
                slots[READ_BYTE()] = PEEK1();
                DISPATCH();
            }
            CASE(OP_GET_UPVALUE) {
                PUSH(*frame->closure->upvalues[READ_BYTE()]->location);
                DISPATCH();
            }
            CASE(OP_SET_UPVALUE) {
                noxBarrier(vm, PEEK1());
                *frame->closure->upvalues[READ_BYTE()]->location = PEEK1();
                DISPATCH();
            }
            CASE(OP_CLOSE_UPVALUE) {
                closeUpvalues(vm, vm->exec.stackTop - 1);
                DROP();
                DISPATCH();
            }
            CASE(OP_GET_GLOBAL) {
                uint16_t slot = READ_SHORT();
                Value value = vm->globalValues.values[slot];
                if (IS_UNDEFINED(value)) {
                    SYNC_IP(), noxRuntimeError(vm, "name", "Undefined variable '%s'", AS_STRING(vm->globalNames.values[slot])->chars);
                    goto handleError;
                }
                PUSH(value);
                DISPATCH();
            }
            CASE(OP_DEFINE_GLOBAL) {
                vm->globalValues.values[READ_SHORT()] = PEEK1();
                DROP();
                DISPATCH();
            }
            CASE(OP_SET_GLOBAL) {
                uint16_t slot = READ_SHORT();
                if (IS_UNDEFINED(vm->globalValues.values[slot])) {
                    SYNC_IP(), noxRuntimeError(vm, "name", "Undefined variable '%s'", AS_STRING(vm->globalNames.values[slot])->chars);
                    goto handleError;
                }
                vm->globalValues.values[slot] = PEEK1();
                DISPATCH();
            }
            CASE(OP_EQUAL) {
                Value b = PEEK1();
                Value a = PEEK2();
                bool equal = noxValuesEqual(a, b);
                if (!equal && IS_OBJ(a) && HAS_OPERATORS(a)) {
                    // Two different objects: equal if their class says so.
                    OPERATOR(OPERATOR_EQUAL, 2, NULL, false);
                }
                DROP();
                vm->exec.stackTop[-1] = BOOL_VAL(equal);
                DISPATCH();
            }
            CASE(OP_NOT_EQUAL) {
                Value b = PEEK1();
                Value a = PEEK2();
                bool equal = noxValuesEqual(a, b);
                if (!equal && IS_OBJ(a) && HAS_OPERATORS(a)) {
                    // The opposite of what `==` of the class answers, so
                    // that has to return first.
                    SYNC_IP();
                    int found = runOperator(vm, OPERATOR_EQUAL, 2);
                    if (found < 0) {
                        goto handleError;
                    }
                    LOAD_FRAME();
                    if (found > 0) {
                        vm->exec.stackTop[-1] = BOOL_VAL(noxValueFalsey(PEEK1()));
                        DISPATCH();
                    }
                }
                DROP();
                vm->exec.stackTop[-1] = BOOL_VAL(!equal);
                DISPATCH();
            }
            CASE(OP_GREATER) {
                if (!IS_NUMBER(PEEK1()) || !IS_NUMBER(PEEK2())) {
                    if (IS_STRING(PEEK1()) && IS_STRING(PEEK2())) {
                        int order = noxCompareStrings(AS_STRING(PEEK2()), AS_STRING(PEEK1()));
                        DROP();
                        vm->exec.stackTop[-1] = BOOL_VAL(order > 0);
                        DISPATCH();
                    }
                    OPERATOR(OPERATOR_LESS, 2, NULL, true);
                    SYNC_IP(), noxComparisonError(vm);
                    goto handleError;
                }
                Number b = AS_NUMBER(POP());
                Number a = AS_NUMBER(POP());
                PUSH(BOOL_VAL(a > b));
                DISPATCH();
            }
            CASE(OP_GREATER_EQUAL) {
                if (!IS_NUMBER(PEEK1()) || !IS_NUMBER(PEEK2())) {
                    if (IS_STRING(PEEK1()) && IS_STRING(PEEK2())) {
                        int order = noxCompareStrings(AS_STRING(PEEK2()), AS_STRING(PEEK1()));
                        DROP();
                        vm->exec.stackTop[-1] = BOOL_VAL(order >= 0);
                        DISPATCH();
                    }
                    OPERATOR(OPERATOR_LESS_EQUAL, 2, NULL, true);
                    SYNC_IP(), noxComparisonError(vm);
                    goto handleError;
                }
                Number b = AS_NUMBER(POP());
                Number a = AS_NUMBER(POP());
                PUSH(BOOL_VAL(a >= b));
                DISPATCH();
            }
            CASE(OP_LESS) {
                if (!IS_NUMBER(PEEK1()) || !IS_NUMBER(PEEK2())) {
                    if (IS_STRING(PEEK1()) && IS_STRING(PEEK2())) {
                        int order = noxCompareStrings(AS_STRING(PEEK2()), AS_STRING(PEEK1()));
                        DROP();
                        vm->exec.stackTop[-1] = BOOL_VAL(order < 0);
                        DISPATCH();
                    }
                    OPERATOR(OPERATOR_LESS, 2, NULL, false);
                    SYNC_IP(), noxComparisonError(vm);
                    goto handleError;
                }
                Number b = AS_NUMBER(POP());
                Number a = AS_NUMBER(POP());
                PUSH(BOOL_VAL(a < b));
                DISPATCH();
            }
            CASE(OP_LESS_EQUAL) {
                if (!IS_NUMBER(PEEK1()) || !IS_NUMBER(PEEK2())) {
                    if (IS_STRING(PEEK1()) && IS_STRING(PEEK2())) {
                        int order = noxCompareStrings(AS_STRING(PEEK2()), AS_STRING(PEEK1()));
                        DROP();
                        vm->exec.stackTop[-1] = BOOL_VAL(order <= 0);
                        DISPATCH();
                    }
                    OPERATOR(OPERATOR_LESS_EQUAL, 2, NULL, false);
                    SYNC_IP(), noxComparisonError(vm);
                    goto handleError;
                }
                Number b = AS_NUMBER(POP());
                Number a = AS_NUMBER(POP());
                PUSH(BOOL_VAL(a <= b));
                DISPATCH();
            }
            CASE(OP_ADD) {
                if (!IS_NUMBER(PEEK1()) || !IS_NUMBER(PEEK2())) {
                    OPERATOR(OPERATOR_ADD, 2, NULL, false);
                    SYNC_IP(), noxAddOperandsError(vm);
                    goto handleError;
                }
                Number b = AS_NUMBER(POP());
                Number a = AS_NUMBER(POP());
                PUSH(NUMBER_VAL(a + b));
                DISPATCH();
            }
            CASE(OP_SUBTRACT) {
                if (!IS_NUMBER(PEEK1()) || !IS_NUMBER(PEEK2())) {
                    OPERATOR(OPERATOR_SUBTRACT, 2, NULL, false);
                    SYNC_IP(), noxNumberOperandsError(vm);
                    goto handleError;
                }
                Number b = AS_NUMBER(POP());
                Number a = AS_NUMBER(POP());
                PUSH(NUMBER_VAL(a - b));
                DISPATCH();
            }
            CASE(OP_MULTIPLY) {
                if (!IS_NUMBER(PEEK1()) || !IS_NUMBER(PEEK2())) {
                    OPERATOR(OPERATOR_MULTIPLY, 2, NULL, false);
                    SYNC_IP(), noxNumberOperandsError(vm);
                    goto handleError;
                }
                Number b = AS_NUMBER(POP());
                Number a = AS_NUMBER(POP());
                PUSH(NUMBER_VAL(a * b));
                DISPATCH();
            }
            CASE(OP_DIVIDE) {
                if (!IS_NUMBER(PEEK1()) || !IS_NUMBER(PEEK2())) {
                    OPERATOR(OPERATOR_DIVIDE, 2, NULL, false);
                    SYNC_IP(), noxNumberOperandsError(vm);
                    goto handleError;
                }
                Number b = AS_NUMBER(POP());
                Number a = AS_NUMBER(POP());
                PUSH(NUMBER_VAL(a / b));
                DISPATCH();
            }
            CASE(OP_MODULO) {
                if (!IS_NUMBER(PEEK1()) || !IS_NUMBER(PEEK2())) {
                    SYNC_IP(), noxNumberOperandsError(vm);
                    goto handleError;
                }
                Number b = AS_NUMBER(POP());
                Number a = AS_NUMBER(POP());
                // Floored modulo: the result takes the sign of the divisor.
                Number r = fmod(a, b);
                if (r != 0 && ((r < 0) != (b < 0))) {
                    r += b;
                } else if (r == 0) {
                    r = 0.0;  // Normalize -0 so `-6 % 3` prints 0.
                }
                PUSH(NUMBER_VAL(r));
                DISPATCH();
            }
            CASE(OP_INT_DIVIDE) {
                if (!IS_NUMBER(PEEK1()) || !IS_NUMBER(PEEK2())) {
                    SYNC_IP(), noxNumberOperandsError(vm);
                    goto handleError;
                }
                Number b = AS_NUMBER(POP());
                Number a = AS_NUMBER(POP());
                // Floored, so that a == (a \ b) * b + a % b.
                PUSH(NUMBER_VAL(floor(a / b)));
                DISPATCH();
            }
            CASE(OP_POWER) {
                if (!IS_NUMBER(PEEK1()) || !IS_NUMBER(PEEK2())) {
                    SYNC_IP(), noxNumberOperandsError(vm);
                    goto handleError;
                }
                Number b = AS_NUMBER(POP());
                Number a = AS_NUMBER(POP());
                PUSH(NUMBER_VAL(noxPow(a, b)));
                DISPATCH();
            }
            CASE(OP_BIT_AND) {
                if (!IS_NUMBER(PEEK1()) || !IS_NUMBER(PEEK2())) {
                    SYNC_IP(), noxNumberOperandsError(vm);
                    goto handleError;
                }
                Number b = AS_NUMBER(POP());
                Number a = AS_NUMBER(POP());
                PUSH(NUMBER_VAL((Number)(toUint32(a) & toUint32(b))));
                DISPATCH();
            }
            CASE(OP_BIT_OR) {
                if (!IS_NUMBER(PEEK1()) || !IS_NUMBER(PEEK2())) {
                    SYNC_IP(), noxNumberOperandsError(vm);
                    goto handleError;
                }
                Number b = AS_NUMBER(POP());
                Number a = AS_NUMBER(POP());
                PUSH(NUMBER_VAL((Number)(toUint32(a) | toUint32(b))));
                DISPATCH();
            }
            CASE(OP_BIT_XOR) {
                if (!IS_NUMBER(PEEK1()) || !IS_NUMBER(PEEK2())) {
                    SYNC_IP(), noxNumberOperandsError(vm);
                    goto handleError;
                }
                Number b = AS_NUMBER(POP());
                Number a = AS_NUMBER(POP());
                PUSH(NUMBER_VAL((Number)(toUint32(a) ^ toUint32(b))));
                DISPATCH();
            }
            CASE(OP_SHIFT_LEFT) {
                if (!IS_NUMBER(PEEK1()) || !IS_NUMBER(PEEK2())) {
                    SYNC_IP(), noxNumberOperandsError(vm);
                    goto handleError;
                }
                Number b = AS_NUMBER(POP());
                Number a = AS_NUMBER(POP());
                PUSH(NUMBER_VAL((Number)(shiftBits(toUint32(a), b))));
                DISPATCH();
            }
            CASE(OP_SHIFT_RIGHT) {
                if (!IS_NUMBER(PEEK1()) || !IS_NUMBER(PEEK2())) {
                    SYNC_IP(), noxNumberOperandsError(vm);
                    goto handleError;
                }
                Number b = AS_NUMBER(POP());
                Number a = AS_NUMBER(POP());
                PUSH(NUMBER_VAL((Number)(shiftBits(toUint32(a), -b))));
                DISPATCH();
            }
            CASE(OP_BIT_NOT) {
                if (!IS_NUMBER(PEEK1())) {
                    SYNC_IP(), noxOperandError(vm, "Operand must be a number", PEEK1(), 0, NULL);
                    goto handleError;
                }
                vm->exec.stackTop[-1] = NUMBER_VAL((Number)(uint32_t)~toUint32(AS_NUMBER(PEEK1())));
                DISPATCH();
            }
            CASE(OP_NOT) {
                vm->exec.stackTop[-1] = BOOL_VAL(noxValueFalsey(PEEK1()));
                DISPATCH();
            }
            CASE(OP_NEGATE) {
                if (!IS_NUMBER(PEEK1())) {
                    OPERATOR(OPERATOR_NEGATE, 1, NULL, false);
                    SYNC_IP(), noxOperandError(vm, "Operand must be a number", PEEK1(), 0, NULL);
                    goto handleError;
                }
                vm->exec.stackTop[-1] = NUMBER_VAL(-AS_NUMBER(PEEK1()));
                DISPATCH();
            }
            CASE(OP_CONCAT) {
                ObjString *small = noxConcatShort(vm, PEEK2(), PEEK1());
                if (small != NULL) {
                    DROP();
                    vm->exec.stackTop[-1] = OBJ_VAL(small);
                    DISPATCH();
                }

                if (IS_MAP(PEEK1()) && IS_MAP(PEEK2()) && AS_MAP(PEEK1())->kind == MAP_PLAIN && AS_MAP(PEEK2())->kind == MAP_PLAIN) {
                    // Two maps: a new one with the keys of both.
                    SYNC_IP();
                    ObjMap *merged = concatMaps(vm, AS_MAP(PEEK2()), AS_MAP(PEEK1()));
                    if (merged == NULL) {
                        goto handleError;
                    }
                    DROP();
                    vm->exec.stackTop[-1] = OBJ_VAL(merged);
                    DISPATCH();
                }
                if (IS_LIST(PEEK1()) && IS_LIST(PEEK2())) {
                    // Two lists: a new one with the items of both.
                    SYNC_IP();
                    ObjList *joined = concatLists(vm, AS_LIST(PEEK2()), AS_LIST(PEEK1()));
                    if (joined == NULL) {
                        goto handleError;
                    }
                    DROP();
                    vm->exec.stackTop[-1] = OBJ_VAL(joined);
                    DISPATCH();
                }

                // Only text and numbers are joined; anything else goes
                // through str() or an interpolation first.
                if ((!IS_STRING(PEEK1()) && !IS_NUMBER(PEEK1())) || (!IS_STRING(PEEK2()) && !IS_NUMBER(PEEK2()))) {
                    SYNC_IP(), noxConcatError(vm);
                    goto handleError;
                }

                // Replace the operands with their string forms in place, so
                // the new strings stay reachable while the result is built.
                ObjString *right = noxStringifyValue(vm, PEEK1());
                if (right != NULL) {
                    vm->exec.stackTop[-1] = OBJ_VAL(right);
                }
                ObjString *left = right != NULL ? noxStringifyValue(vm, PEEK2()) : NULL;
                if (left == NULL) {
                    SYNC_IP(), noxRuntimeError(vm, "memory", "%s", noxOutOfMemory);
                    goto handleError;
                }
                vm->exec.stackTop[-2] = OBJ_VAL(left);
                if ((int64_t)AS_STRING(PEEK2())->length + AS_STRING(PEEK1())->length > NOX_MAX_STRING) {
                    SYNC_IP(), noxRuntimeError(vm, "overflow", "Resulting string too large");
                    goto handleError;
                }
                if (!noxCanAllocate(vm, noxConcatSize(AS_STRING(PEEK2()), AS_STRING(PEEK1())))) {
                    SYNC_IP(), noxRuntimeError(vm, "memory", "%s", noxOutOfMemory);
                    goto handleError;
                }
                ObjString *c = noxConcatStrings(vm, AS_STRING(PEEK2()), AS_STRING(PEEK1()));
                DROP();
                DROP();
                PUSH(OBJ_VAL(c));
                DISPATCH();
            }
            CASE(OP_STRINGIFY) {
                // An interpolated value: anything, as str() shows it.
                if (!IS_STRING(PEEK1()) && !IS_NUMBER(PEEK1())) {
                    ObjString *text = noxStringifyValue(vm, PEEK1());
                    if (text == NULL) {
                        SYNC_IP(), noxRuntimeError(vm, "memory", "%s", noxOutOfMemory);
                        goto handleError;
                    }
                    vm->exec.stackTop[-1] = OBJ_VAL(text);
                }
                DISPATCH();
            }
            CASE(OP_FORMAT) {
                // An interpolated value with a format: "%(value:8.2)".
                int flags = READ_BYTE();
                int width = READ_BYTE();
                int precision = READ_BYTE();
                if ((flags & (NOX_FORMAT_PRECISION | NOX_FORMAT_ZERO)) && !IS_NUMBER(PEEK1())) {
                    SYNC_IP(), noxOperandError(vm, (flags & NOX_FORMAT_PRECISION) ? "Only a number can be given decimals" : "Only a number can be padded with zeros", PEEK1(), 0, NULL);
                    goto handleError;
                }
                ObjString *text = noxFormatValue(vm, PEEK1(), flags, width, precision);
                if (text == NULL) {
                    SYNC_IP(), noxRuntimeError(vm, "memory", "%s", noxOutOfMemory);
                    goto handleError;
                }
                vm->exec.stackTop[-1] = OBJ_VAL(text);
                DISPATCH();
            }
            CASE(OP_LENGTH) {
                Value a = PEEK1();
                int length;
                if (IS_STRING(a)) {
                    length = AS_STRING(a)->length;
                } else if (IS_LIST(a)) {
                    length = AS_LIST(a)->items.count;
                } else if (IS_MAP(a)) {
                    length = AS_MAP(a)->live;
                } else if (IS_RANGE(a)) {
                    length = noxRangeCount(AS_RANGE(a));
                } else {
                    SYNC_IP(), noxOperandError(vm, "Operand must be a string, list, map or range", a, 0, NULL);
                    goto handleError;
                }
                vm->exec.stackTop[-1] = NUMBER_VAL(length);
                DISPATCH();
            }
            CASE(OP_UNPACK) {
                // Replaces a list of exactly [count] values with the values.
                int count = READ_BYTE();
                Value value = PEEK1();
                if (!IS_LIST(value)) {
                    SYNC_IP(), noxOperandError(vm, "Can only unpack a list", value, 0, NULL);
                    goto handleError;
                }
                ObjList *list = AS_LIST(value);
                if (list->items.count != count) {
                    SYNC_IP(), noxRuntimeError(vm, "index", "Expect a list of %d values to unpack but got %d", count, list->items.count);
                    goto handleError;
                }
                DROP();
                for (int i = 0; i < count; i++) {
                    PUSH(list->items.values[i]);
                }
                DISPATCH();
            }
            CASE(OP_NEW_LIST) {
                ObjList *list = noxNewList(vm);
                PUSH(OBJ_VAL(list));
                DISPATCH();
            }
            CASE(OP_LIST_APPEND) {
                // The list stays on the stack below the value while it grows.
                ValueArray *items = &AS_LIST(PEEK2())->items;
                if (items->count == items->capacity && !noxValueArrayRoom(vm, items, 1)) {
                    SYNC_IP(), noxRuntimeError(vm, "memory", "%s", noxOutOfMemory);
                    goto handleError;
                }
                noxWriteValueArray(vm, items, PEEK1());
                DROP();
                DISPATCH();
            }
            CASE(OP_NEW_MAP) {
                ObjMap *map = noxNewMap(vm);
                PUSH(OBJ_VAL(map));
                DISPATCH();
            }
            CASE(OP_MAP_INSERT) {
                ObjMap *map = AS_MAP(PEEKN(2));
                if (map->entryCount == map->entryCapacity && !noxMapRoom(vm, map)) {
                    SYNC_IP(), noxRuntimeError(vm, "memory", "%s", noxOutOfMemory);
                    goto handleError;
                }
                if (IS_STRING(PEEK2())) {
                    noxMapSet(vm, map, PEEK2(), PEEK1());
                    DROP();
                    DROP();
                    DISPATCH();
                }
                const char *error = noxSetIndex(vm, PEEKN(2), PEEK2(), PEEK1());
                if (error != NULL) {
                    SYNC_IP(), noxRuntimeError(vm, ERROR_KIND(error, "index"), "%s", error);
                    goto handleError;
                }
                DROP();
                DROP();
                DISPATCH();
            }
            CASE(OP_GET_GUARDED) {
                if (IS_MAP(PEEK2()) && IS_HIDDEN(AS_MAP(PEEK2()), PEEK1())) {
                    SYNC_IP(), noxPrivateError(vm, AS_MAP(PEEK2()), PEEK1());
                    goto handleError;
                }
                goto getIndex;
            }
            CASE(OP_GET_FIELD) {
                Value *site = frame->closure->function->chunk.constants.values + READ_SHORT();
                if (IS_MAP(PEEK1())) {
                    ObjMap *map = AS_MAP(PEEK1());
                    if (map->kind == MAP_OBJECT) {
                        // Every object of a class keeps a field in the same
                        // place, so the place found for one serves the next.
                        if (IS_OBJ(site[1]) && AS_OBJ(site[1]) == (Obj *)map->parent) {
                            vm->exec.stackTop[-1] = map->entries[(int)AS_NUMBER(site[2])].value;
                            DISPATCH();
                        }
                        int position = noxMapFindPosition(map, site[0]);
                        if (position >= 0) {
                            site[1] = OBJ_VAL(map->parent);
                            site[2] = NUMBER_VAL(position);
                            noxBarrier(vm, site[1]);
                            vm->exec.stackTop[-1] = map->entries[position].value;
                            DISPATCH();
                        }
                    } else {
                        MapEntry *entry = smallMapFind(map, site[0]);
                        if (entry != NULL) {
                            vm->exec.stackTop[-1] = entry->value;
                            DISPATCH();
                        }
                    }
                }
                // Everything else as OP_GET_INDEX does it, with the key on
                // the stack. (There is room: see NOX_FRAME_SLACK.)
                PUSH(site[0]);
                fused = 1;
                goto getIndexFused;
            }
            CASE(OP_GET_INDEX) getIndex: {
                fused = 0;
            getIndexFused:;
                Value result;
                if (IS_MAP(PEEK2())) {
                    // The usual case (x.name) skips the general path.
                    MapEntry *entry = smallMapFind(AS_MAP(PEEK2()), PEEK1());
                    if (entry != NULL) {
                        result = entry->value;
                    } else if (!noxMapLookup(AS_MAP(PEEK2()), PEEK1(), &result)) {
                        if (AS_MAP(PEEK2())->kind != MAP_PLAIN) {
                            SYNC_IP(), noxMemberError(vm, AS_MAP(PEEK2()), PEEK1(), "field");
                            goto handleError;
                        }
                        result = NIL_VAL;
                    }
                    DROP();
                    vm->exec.stackTop[-1] = result;
                    DISPATCH();
                }
                if (IS_USERDATA(PEEK2())) {
                    // May call the type's get function, which may run
                    // anything and move the stack.
                    SYNC_IP();
                    if (!userdataGet(vm, 1 - fused)) {
                        goto handleError;
                    }
                    LOAD_FRAME();
                    DISPATCH();
                }
                const char *error = noxGetIndex(vm, PEEK2(), PEEK1(), &result);
                if (error != NULL) {
                    SYNC_IP();
                    if (!IS_LIST(PEEK2()) && !IS_STRING(PEEK2()) && !IS_RANGE(PEEK2())) {
                        noxOperandError(vm, error, PEEK2(), 1 - fused, NULL);
                    } else {
                        noxRuntimeError(vm, ERROR_KIND(error, "index"), "%s", error);
                    }
                    goto handleError;
                }
                DROP();
                vm->exec.stackTop[-1] = result;
                DISPATCH();
            }
            CASE(OP_SLICE) {
                Value result;
                SYNC_IP();
                const char *error = noxSlice(vm, PEEKN(2), PEEK2(), PEEK1(), &result);
                if (error != NULL) {
                    if (!IS_LIST(PEEKN(2)) && !IS_STRING(PEEKN(2)) && !IS_RANGE(PEEKN(2))) {
                        noxOperandError(vm, error, PEEKN(2), 2, NULL);
                    } else {
                        noxRuntimeError(vm, ERROR_KIND(error, "index"), "%s", error);
                    }
                    goto handleError;
                }
                DROP();
                DROP();
                vm->exec.stackTop[-1] = result;
                DISPATCH();
            }
            CASE(OP_SET_GUARDED) {
                if (IS_MAP(PEEKN(2)) && IS_HIDDEN(AS_MAP(PEEKN(2)), PEEK2())) {
                    SYNC_IP(), noxPrivateError(vm, AS_MAP(PEEKN(2)), PEEK2());
                    goto handleError;
                }
                goto setIndex;
            }
            CASE(OP_SET_FIELD) {
                Value *site = frame->closure->function->chunk.constants.values + READ_SHORT();
                if (IS_MAP(PEEK2())) {
                    ObjMap *map = AS_MAP(PEEK2());
                    if (map->kind == MAP_OBJECT) {
                        bool known = IS_OBJ(site[1]) && AS_OBJ(site[1]) == (Obj *)map->parent;
                        int position = known ? (int)AS_NUMBER(site[2]) : noxMapFindPosition(map, site[0]);
                        if (position >= 0) {
                            if (!known) {
                                site[1] = OBJ_VAL(map->parent);
                                site[2] = NUMBER_VAL(position);
                                noxBarrier(vm, site[1]);
                            }
                            noxBarrier(vm, PEEK1());
                            map->entries[position].value = PEEK1();
                            vm->exec.stackTop[-2] = PEEK1();
                            DROP();
                            DISPATCH();
                        }
                    } else if (map->kind == MAP_PLAIN && !IS_NIL(PEEK1())) {
                        MapEntry *entry = smallMapFind(map, site[0]);
                        if (entry != NULL) {
                            noxBarrier(vm, PEEK1());
                            entry->value = PEEK1();
                            vm->exec.stackTop[-2] = PEEK1();
                            DROP();
                            DISPATCH();
                        }
                    }
                }
                // Everything else as OP_SET_INDEX does it, with the key
                // between the container and the value.
                vm->exec.stackTop[0] = vm->exec.stackTop[-1];
                vm->exec.stackTop[-1] = site[0];
                vm->exec.stackTop++;
                fused = 1;
                goto setIndexFused;
            }
            CASE(OP_SET_INDEX) setIndex: {
                fused = 0;
            setIndexFused:;
                if (IS_MAP(PEEKN(2)) && AS_MAP(PEEKN(2))->kind != MAP_PLAIN) {
                    // An object keeps exactly the fields of its class, and
                    // a class is closed.
                    ObjMap *map = AS_MAP(PEEKN(2));
                    if (map->kind == MAP_CLASS) {
                        SYNC_IP(), noxRuntimeError(vm, "type", "A class cannot be changed (%s)", noxClassOf(map)->name->chars);
                        goto handleError;
                    }
                    if (map->kind == MAP_MODULE) {
                        SYNC_IP(), noxRuntimeError(vm, "type", "A module cannot be changed (%s)", noxModuleName(vm, map));
                        goto handleError;
                    }
                    MapEntry *entry = smallMapFind(map, PEEK2());
                    if (entry != NULL) {
                        noxBarrier(vm, PEEK1());
                        entry->value = PEEK1();
                    } else if (!noxMapReplace(vm, map, PEEK2(), PEEK1())) {
                        SYNC_IP(), noxMemberError(vm, map, PEEK2(), "field");
                        goto handleError;
                    }
                    vm->exec.stackTop[-3] = PEEK1();
                    DROP();
                    DROP();
                    DISPATCH();
                }
                if (IS_MAP(PEEKN(2)) && IS_STRING(PEEK2())) {
                    // x.name = value: a string is always a valid key.
                    MapEntry *entry = IS_NIL(PEEK1()) ? NULL : smallMapFind(AS_MAP(PEEKN(2)), PEEK2());
                    if (entry != NULL) {
                        noxBarrier(vm, PEEK1());
                        entry->value = PEEK1();
                    } else {
                        ObjMap *map = AS_MAP(PEEKN(2));
                        if (map->entryCount == map->entryCapacity && !noxMapRoom(vm, map)) {
                            SYNC_IP(), noxRuntimeError(vm, "memory", "%s", noxOutOfMemory);
                            goto handleError;
                        }
                        noxMapSet(vm, map, PEEK2(), PEEK1());
                    }
                    vm->exec.stackTop[-3] = PEEK1();
                    DROP();
                    DROP();
                    DISPATCH();
                }
                if (IS_USERDATA(PEEKN(2))) {
                    SYNC_IP();
                    if (!userdataSet(vm, 2 - fused)) {
                        goto handleError;
                    }
                    LOAD_FRAME();
                    DISPATCH();
                }
                const char *error = noxSetIndex(vm, PEEKN(2), PEEK2(), PEEK1());
                if (error != NULL) {
                    SYNC_IP();
                    if (!IS_LIST(PEEKN(2)) && !IS_MAP(PEEKN(2))) {
                        noxOperandError(vm, error, PEEKN(2), 2 - fused, NULL);
                    } else {
                        noxRuntimeError(vm, ERROR_KIND(error, "index"), "%s", error);
                    }
                    goto handleError;
                }
                // Like any assignment, this leaves the assigned value.
                vm->exec.stackTop[-3] = PEEK1();
                DROP();
                DROP();
                DISPATCH();
            }
            CASE(OP_FOR_ITER) {
                Value *iterable = &slots[READ_BYTE()];
                Value *state = iterable + 1;  // The position, a hidden local too.
                int names = READ_BYTE();
                uint16_t offset = READ_SHORT();
                int position = (int)AS_NUMBER(*state);

                if (IS_RANGE(*iterable)) {
                    // The position counts steps; multiplying, not adding up,
                    // keeps fractional steps from drifting.
                    ObjRange *range = AS_RANGE(*iterable);
                    double steps = AS_NUMBER(*state);
                    double number = range->start + steps * range->step;
                    if (range->step > 0 ? !(number < range->end) : !(number > range->end)) {
                        ip += offset;
                        DISPATCH();
                    }
                    if (names == 2) {
                        PUSH(NUMBER_VAL(steps));
                    }
                    PUSH(NUMBER_VAL(number));
                    *state = NUMBER_VAL(steps + 1);
                } else if (IS_LIST(*iterable)) {
                    ObjList *list = AS_LIST(*iterable);
                    if (position >= list->items.count) {
                        ip += offset;
                        DISPATCH();
                    }
                    if (names == 2) {
                        PUSH(NUMBER_VAL(position));
                    }
                    PUSH(list->items.values[position]);
                    *state = NUMBER_VAL(position + 1);
                } else if (IS_MAP(*iterable)) {
                    Value key, value;
                    if (!noxMapNext(AS_MAP(*iterable), &position, &key, &value)) {
                        ip += offset;
                        DISPATCH();
                    }
                    PUSH(key);
                    if (names == 2) {
                        PUSH(value);
                    }
                    *state = NUMBER_VAL(position);
                } else if (IS_STRING(*iterable)) {
                    ObjString *string = AS_STRING(*iterable);
                    if (position >= string->length) {
                        ip += offset;
                        DISPATCH();
                    }
                    if (names == 2) {
                        PUSH(NUMBER_VAL(position));
                    }
                    ObjString *character = noxCopyString(vm, string->chars + position, 1);
                    PUSH(OBJ_VAL(character));
                    *state = NUMBER_VAL(position + 1);
                } else if (IS_FIBER(*iterable)) {
                    // Resume it until it finishes; what it returns is not a
                    // loop value. The resume's result takes the fiber's slot.
                    ObjFiber *fiber = AS_FIBER(*iterable);
                    if (fiber->status == FIBER_DONE) {
                        ip += offset;
                        DISPATCH();
                    }
                    if (names == 2) {
                        PUSH(NUMBER_VAL(position));
                    }
                    PUSH(OBJ_VAL(fiber));
                    SYNC_IP();
                    if (!resumeFiber(vm, fiber, 0)) {
                        goto handleError;
                    }
                    if (fiber->status == FIBER_DONE) {
                        vm->exec.stackTop -= names == 2 ? 2 : 1;
                        ip += offset;
                        DISPATCH();
                    }
                    *state = NUMBER_VAL(position + 1);
                } else {
                    SYNC_IP(), noxRuntimeError(vm, "type", "Can only iterate over lists, maps, strings, fibers and ranges (got %s)", noxDescribeType(*iterable));
                    goto handleError;
                }
                DISPATCH();
            }
            CASE(OP_IMPORT) {
                ObjString *name = READ_STRING();

                Value cached;
                if (noxTableGet(&vm->modules, name, &cached)) {
                    PUSH(cached);
                    DISPATCH();
                }

                for (int i = 0; i < vm->exec.frameCount; i++) {
                    if (vm->exec.frames[i].module != NULL && noxStringsEqual(vm->exec.frames[i].module, name)) {
                        SYNC_IP(), noxRuntimeError(vm, "import", "Cyclic import of module '%s'", name->chars);
                        goto handleError;
                    }
                }

                if (vm->config.load == NULL) {
                    SYNC_IP(), noxRuntimeError(vm, "import", "Cannot import module '%s' without a module loader", name->chars);
                    goto handleError;
                }

                // The loader pushes the source in an API window of its own.
                int base = (int)(vm->exec.stackTop - vm->exec.stack);
                int savedApiStart = vm->exec.apiStart;
                vm->exec.apiStart = base;
                SYNC_IP();  // The loader may run code and report errors.
                bool found = vm->config.load(vm, name->chars);
                vm->exec.apiStart = savedApiStart;

                if (vm->errorState == ERROR_PENDING) {
                    vm->exec.stackTop = vm->exec.stack + base;
                    if (vm->errorHasValue) {
                        vm->errorHasValue = false;
                        noxRaiseValue(vm, vm->errorValue, vm->errorKind);
                    } else {
                        SYNC_IP(), noxRuntimeError(vm, vm->errorKind, "%s", vm->errorMessage);
                    }
                    goto handleError;
                }

                Value source = vm->exec.stackTop > vm->exec.stack + base ? vm->exec.stackTop[-1] : NIL_VAL;
                vm->exec.stackTop = vm->exec.stack + base;
                if (!found || !IS_STRING(source)) {
                    SYNC_IP(), noxRuntimeError(vm, "import", "Cannot find module '%s'", name->chars);
                    goto handleError;
                }

                // Keep the source alive while compiling, then replace it with
                // the module's function and closure.
                PUSH(source);
                ObjFunction *function = noxCompileModule(vm, name->chars, noxCString(vm, AS_STRING(source)));
                if (function == NULL) {
                    DROP();
                    SYNC_IP(), noxRuntimeError(vm, "import", "Cannot compile module '%s'", name->chars);
                    goto handleError;
                }
                vm->exec.stackTop[-1] = OBJ_VAL(function);
                ObjClosure *closure = noxNewClosure(vm, function);
                vm->exec.stackTop[-1] = OBJ_VAL(closure);

                SYNC_IP();
                if (!callValue(vm, OBJ_VAL(closure), 0)) {
                    goto handleError;
                }
                LOAD_FRAME();
                frame->module = name;
                DISPATCH();
            }
            CASE(OP_TRY) {
                uint16_t offset = READ_SHORT();
                if (vm->exec.handlerCount == vm->exec.handlerCapacity) {
                    if (vm->exec.handlerCount == NOX_MAX_TRY) {
                        SYNC_IP(), noxRuntimeError(vm, "overflow", "Too many try blocks and defers open at once");
                        goto handleError;
                    }
                    int capacity = vm->exec.handlerCapacity < 8 ? 8 : vm->exec.handlerCapacity * 2;
                    vm->exec.handlers = (TryHandler *)growStack(vm, vm->exec.handlers, sizeof(TryHandler) * vm->exec.handlerCapacity, sizeof(TryHandler) * capacity);
                    vm->exec.handlerCapacity = capacity;
                }
                TryHandler *handler = &vm->exec.handlers[vm->exec.handlerCount++];
                handler->frameCount = vm->exec.frameCount;
                handler->stackSlot = (int)(vm->exec.stackTop - vm->exec.stack);
                handler->ip = ip + offset;
                DISPATCH();
            }
            CASE(OP_END_TRY) {
                // The try block that ends is this frame's latest.
                NOX_ASSERT(vm->exec.handlerCount > 0 && vm->exec.handlers[vm->exec.handlerCount - 1].frameCount == vm->exec.frameCount);
                vm->exec.handlerCount--;
                DISPATCH();
            }
            CASE(OP_DUP) {
                Value a = PEEK1();
                PUSH(a);
                DISPATCH();
            }
            CASE(OP_DUP2) {
                Value a = PEEK2();
                Value b = PEEK1();
                PUSH(a);
                PUSH(b);
                DISPATCH();
            }
            CASE(OP_JUMP) {
                uint16_t offset = READ_SHORT();
                ip += offset;
                DISPATCH();
            }
            CASE(OP_ADD_CONST) {
                Value constant = READ_CONSTANT();
                if (!IS_NUMBER(PEEK1())) {
                    OPERATOR(OPERATOR_ADD, 2, &constant, false);
                    SYNC_IP(), noxAddConstError(vm);
                    goto handleError;
                }
                vm->exec.stackTop[-1] = NUMBER_VAL(AS_NUMBER(PEEK1()) + AS_NUMBER(constant));
                DISPATCH();
            }
            CASE(OP_SUBTRACT_CONST) {
                Value constant = READ_CONSTANT();
                if (!IS_NUMBER(PEEK1())) {
                    OPERATOR(OPERATOR_SUBTRACT, 2, &constant, false);
                    SYNC_IP(), noxOperandError(vm, "Operands must be numbers", PEEK1(), 0, "left operand");
                    goto handleError;
                }
                vm->exec.stackTop[-1] = NUMBER_VAL(AS_NUMBER(PEEK1()) - AS_NUMBER(constant));
                DISPATCH();
            }
            CASE(OP_MULTIPLY_CONST) {
                Value constant = READ_CONSTANT();
                if (!IS_NUMBER(PEEK1())) {
                    OPERATOR(OPERATOR_MULTIPLY, 2, &constant, false);
                    SYNC_IP(), noxOperandError(vm, "Operands must be numbers", PEEK1(), 0, "left operand");
                    goto handleError;
                }
                vm->exec.stackTop[-1] = NUMBER_VAL(AS_NUMBER(PEEK1()) * AS_NUMBER(constant));
                DISPATCH();
            }
            CASE(OP_LESS_CONST) {
                Value constant = READ_CONSTANT();
                if (!IS_NUMBER(PEEK1())) {
                    OPERATOR(OPERATOR_LESS, 2, &constant, false);
                    SYNC_IP(), noxOperandError(vm, "Operands must be two numbers or two strings", PEEK1(), 0, "left operand");
                    goto handleError;
                }
                vm->exec.stackTop[-1] = BOOL_VAL(AS_NUMBER(PEEK1()) < AS_NUMBER(constant));
                DISPATCH();
            }
            CASE(OP_LESS_EQUAL_CONST) {
                Value constant = READ_CONSTANT();
                if (!IS_NUMBER(PEEK1())) {
                    OPERATOR(OPERATOR_LESS_EQUAL, 2, &constant, false);
                    SYNC_IP(), noxOperandError(vm, "Operands must be two numbers or two strings", PEEK1(), 0, "left operand");
                    goto handleError;
                }
                vm->exec.stackTop[-1] = BOOL_VAL(AS_NUMBER(PEEK1()) <= AS_NUMBER(constant));
                DISPATCH();
            }
            CASE(OP_GREATER_CONST) {
                Value constant = READ_CONSTANT();
                if (!IS_NUMBER(PEEK1())) {
                    SYNC_IP(), noxOperandError(vm, "Operands must be two numbers or two strings", PEEK1(), 0, "left operand");
                    goto handleError;
                }
                vm->exec.stackTop[-1] = BOOL_VAL(AS_NUMBER(PEEK1()) > AS_NUMBER(constant));
                DISPATCH();
            }
            CASE(OP_GREATER_EQUAL_CONST) {
                Value constant = READ_CONSTANT();
                if (!IS_NUMBER(PEEK1())) {
                    SYNC_IP(), noxOperandError(vm, "Operands must be two numbers or two strings", PEEK1(), 0, "left operand");
                    goto handleError;
                }
                vm->exec.stackTop[-1] = BOOL_VAL(AS_NUMBER(PEEK1()) >= AS_NUMBER(constant));
                DISPATCH();
            }
            CASE(OP_SET_LOCAL_POP) {
                slots[READ_BYTE()] = PEEK1();
                DROP();
                DISPATCH();
            }
            CASE(OP_SET_UPVALUE_POP) {
                noxBarrier(vm, PEEK1());
                *frame->closure->upvalues[READ_BYTE()]->location = PEEK1();
                DROP();
                DISPATCH();
            }
            CASE(OP_SET_GLOBAL_POP) {
                uint16_t slot = READ_SHORT();
                if (IS_UNDEFINED(vm->globalValues.values[slot])) {
                    SYNC_IP(), noxRuntimeError(vm, "name", "Undefined variable '%s'", AS_STRING(vm->globalNames.values[slot])->chars);
                    goto handleError;
                }
                vm->globalValues.values[slot] = PEEK1();
                DROP();
                DISPATCH();
            }
            CASE(OP_JUMP_IF_FALSE) {
                uint16_t offset = READ_SHORT();
                if (noxValueFalsey(PEEK1()))
                    ip += offset;

                DROP();
                DISPATCH();
            }
            CASE(OP_JUMP_IF_GIVEN) {
                // An argument the caller left out is no value at all
                // (callValue): its default is what comes next.
                uint16_t offset = READ_SHORT();
                if (!IS_UNDEFINED(PEEK1()))
                    ip += offset;

                DROP();
                DISPATCH();
            }
            CASE(OP_AND) {
                uint16_t offset = READ_SHORT();
                if (noxValueFalsey(PEEK1()))
                    ip += offset;

                DISPATCH();
            }
            CASE(OP_OR) {
                uint16_t offset = READ_SHORT();
                if (!noxValueFalsey(PEEK1()))
                    ip += offset;

                DISPATCH();
            }
            CASE(OP_LOOP) {
                uint16_t offset = READ_SHORT();
                if (--vm->poll <= 0) {
                    SYNC_IP();
                    if (!pollSignals(vm)) {
                        goto handleError;
                    }
                }
                ip -= offset;
                DISPATCH();
            }
            CASE(OP_METHOD_GUARDED) {
                // The name is read again by OP_METHOD.
                Value name = frame->closure->function->chunk.constants.values[(ip[0] << 8) | ip[1]];
                if (IS_MAP(PEEK1()) && IS_HIDDEN(AS_MAP(PEEK1()), name)) {
                    SYNC_IP(), noxPrivateError(vm, AS_MAP(PEEK1()), name);
                    goto handleError;
                }
                goto method;
            }
            CASE(OP_METHOD) method: {
                // receiver->name(...): the receiver becomes the function
                // called `name`, then the receiver, the first argument. An
                // object or a map finds it among its own; a string, a list,
                // a number, and a plain map that has no such key, in the
                // module of their type.
                //
                // The two constants after the name remember the last class
                // an object had here and the function it found: classes do
                // not change and a field is in every object of its class,
                // so the same class gives the same function again.
                Value *site = frame->closure->function->chunk.constants.values + READ_SHORT();
                Value name = site[0];
                Value receiver = PEEK1();
                Value function = NIL_VAL;
                ObjMap *methods = NULL;
                if (IS_MAP(receiver) && AS_MAP(receiver)->kind == MAP_OBJECT) {
                    ObjMap *object = AS_MAP(receiver);
                    if (IS_OBJ(site[1]) && AS_OBJ(site[1]) == (Obj *)object->parent) {
                        function = site[2];
                    } else if (!noxMapGet(object, name, &function) && noxMapLookup(object->parent, name, &function) &&
                               !IS_NIL(function)) {
                        site[1] = OBJ_VAL(object->parent);
                        site[2] = function;
                        noxBarrier(vm, site[1]);
                        noxBarrier(vm, site[2]);
                    }
                } else if (IS_MAP(receiver)) {
                    MapEntry *entry = smallMapFind(AS_MAP(receiver), name);
                    if (entry != NULL) {
                        function = entry->value;
                    } else {
                        noxMapLookup(AS_MAP(receiver), name, &function);
                    }
                    // A module is a map too, one that cannot be changed:
                    // the map functions that would refuse.
                    if (AS_MAP(receiver)->kind == MAP_PLAIN || AS_MAP(receiver)->kind == MAP_MODULE) {
                        methods = vm->typeMethods[METHODS_MAP];
                    }
                } else if (IS_USERDATA(receiver)) {
                    // May call the type's get function.
                    PUSH(receiver);
                    PUSH(name);
                    SYNC_IP();
                    if (!userdataGet(vm, 1)) {
                        goto handleError;
                    }
                    LOAD_FRAME();
                    function = POP();
                } else if (IS_STRING(receiver)) {
                    methods = vm->typeMethods[METHODS_STRING];
                } else if (IS_LIST(receiver)) {
                    methods = vm->typeMethods[METHODS_LIST];
                } else if (IS_NUMBER(receiver)) {
                    methods = vm->typeMethods[METHODS_NUMBER];
                } else if (IS_FIBER(receiver)) {
                    methods = vm->typeMethods[METHODS_FIBER];
                }
                if (IS_NIL(function) && methods != NULL) {
                    noxMapGet(methods, name, &function);
                }
                if (IS_NIL(function)) {
                    SYNC_IP();
                    if (IS_MAP(receiver) && AS_MAP(receiver)->kind != MAP_PLAIN) {
                        noxMemberError(vm, AS_MAP(receiver), name, "method");
                    } else if (IS_MAP(receiver) || IS_USERDATA(receiver)) {
                        noxRuntimeError(vm, "type", "Can only call functions and fibers (method '%s' is nil)", AS_STRING(name)->chars);
                    } else if (methods != NULL) {
                        noxRuntimeError(vm, "name", "No method '%s' on %s", AS_STRING(name)->chars, noxDescribeType(receiver));
                    } else {
                        noxOperandError(vm, "This value has no methods", receiver, 0, NULL);
                    }
                    goto handleError;
                }
                vm->exec.stackTop[-1] = function;
                PUSH(receiver);
                DISPATCH();
            }
            CASE(OP_CALL) {
                uint8_t argCount = READ_BYTE();
                SYNC_IP();
                if (--vm->poll <= 0 && !pollSignals(vm)) {
                    goto handleError;
                }
                Value callee = PEEKN(argCount);

                // Fast path: a script function with the right arity, a free
                // frame and room on the stack (the common case). Anything
                // else, errors included, goes through callValue. Frame
                // capacities are powers of two up to NOX_FRAMES_MAX, so a free
                // frame is never past the limit.
                if (IS_OBJ(callee) && OBJ_TYPE(callee) == OBJ_CLOSURE) {
                    ObjClosure *closure = AS_CLOSURE(callee);
                    ObjFunction *function = closure->function;
                    if (argCount == function->arity && vm->exec.frameCount < vm->exec.frameCapacity &&
                        (vm->exec.stackTop - vm->exec.stack) + function->maxSlots + NOX_FRAME_SLACK <= vm->exec.stackCapacity) {
                        frame = &vm->exec.frames[vm->exec.frameCount++];
                        frame->closure = closure;
                        frame->ip = ip = function->chunk.code.values;
                        frame->slots = slots = vm->exec.stackTop - argCount - 1;
                        frame->module = NULL;
                        DISPATCH();
                    }
                }

                if (!IS_OBJ(callee) || (OBJ_TYPE(callee) != OBJ_CLOSURE && OBJ_TYPE(callee) != OBJ_NATIVE &&
                                        OBJ_TYPE(callee) != OBJ_FIBER && !IS_CLASS(callee))) {
                    noxOperandError(vm, "Can only call functions and fibers", callee, argCount, NULL);
                    goto handleError;
                }

                if (IS_CLASS(callee) ? !construct(vm, AS_CLASS(callee), argCount) : !callValue(vm, callee, argCount)) {
                    goto handleError;
                }

                LOAD_FRAME();
                DISPATCH();
            }
            CASE(OP_CLASS) {
                ObjString *name = READ_STRING();
                SYNC_IP();
                declareClass(vm, name, frame->closure->function);
                DISPATCH();
            }
            CASE(OP_INHERIT) {
                // The class, still empty, and what it inherits from.
                ObjClass *klass = AS_CLASS(PEEK2());
                SYNC_IP();
                if (!IS_CLASS(PEEK1())) {
                    noxOperandError(vm, "A class can only inherit from a class", PEEK1(), 0, NULL);
                    goto handleError;
                }
                ObjClass *parent = AS_CLASS(PEEK1());
                if (!noxMapSetParent(vm, &klass->map, &parent->map)) {
                    noxRuntimeError(vm, "overflow", "Too many classes inherit from one another");
                    goto handleError;
                }
                // It starts with the fields, initializers and init of its
                // parent.
                noxMapCopyEntries(vm, klass->fields, parent->fields);
                for (int i = 0; i < parent->initializers.count; i++) {
                    noxWriteValueArray(vm, &klass->initializers, parent->initializers.values[i]);
                }
                klass->init = parent->init;
                noxBarrierObject(vm, klass->init);
                DROP();
                DISPATCH();
            }
            CASE(OP_CLASS_METHOD) {
                Value name = READ_CONSTANT();
                ObjClass *klass = AS_CLASS(PEEK2());
                Value existing;
                SYNC_IP();
                if (noxMapGet(&klass->map, name, &existing) || noxMapGet(klass->fields, name, &existing)) {
                    noxRuntimeError(vm, "name", "%s already has '%s'", klass->name->chars, AS_STRING(name)->chars);
                    goto handleError;
                }
                if (!noxMapRoom(vm, &klass->map)) {
                    noxRuntimeError(vm, "memory", "%s", noxOutOfMemory);
                    goto handleError;
                }
                noxMapSet(vm, &klass->map, name, PEEK1());
                if (AS_STRING(name)->length == 4 && memcmp(AS_STRING(name)->chars, "init", 4) == 0) {
                    klass->init = AS_CLOSURE(PEEK1());
                }
                DROP();
                DISPATCH();
            }
            CASE(OP_CLASS_FIELD) {
                Value name = READ_CONSTANT();
                ObjClass *klass = AS_CLASS(PEEK2());
                Value existing;
                SYNC_IP();
                if (noxMapGet(&klass->map, name, &existing) || noxMapFindPosition(klass->fields, name) >= 0) {
                    noxRuntimeError(vm, "name", "%s already has '%s'", klass->name->chars, AS_STRING(name)->chars);
                    goto handleError;
                }
                if (klass->fields->live >= NOX_MAX_FIELDS) {
                    noxRuntimeError(vm, "overflow", "Too many fields in %s", klass->name->chars);
                    goto handleError;
                }
                if (!noxMapRoom(vm, klass->fields)) {
                    noxRuntimeError(vm, "memory", "%s", noxOutOfMemory);
                    goto handleError;
                }
                noxMapAdd(vm, klass->fields, name, PEEK1());
                DROP();
                DISPATCH();
            }
            CASE(OP_CLASS_INITIALIZER) {
                ObjClass *klass = AS_CLASS(PEEK2());
                SYNC_IP();
                if (!noxValueArrayRoom(vm, &klass->initializers, 1)) {
                    noxRuntimeError(vm, "memory", "%s", noxOutOfMemory);
                    goto handleError;
                }
                noxBarrier(vm, PEEK1());
                noxWriteValueArray(vm, &klass->initializers, PEEK1());
                DROP();
                DISPATCH();
            }
            CASE(OP_RAISE) {
                // The error a defer caught, raised again as it was.
                SYNC_IP();
                noxRaiseValue(vm, PEEK1(), "error");
                goto handleError;
            }
            CASE(OP_HOOK) {
                // Only in scripts compiled under nox_set_debug: a function
                // was entered, a statement starts or a function is about
                // to return.
                uint8_t event = READ_BYTE();
                if (vm->hookMask & event) {
                    SYNC_IP();
                    noxRunHook(vm, event);
                    LOAD_FRAME();
                }
                // A hook or a debugger that interrupted stops the script
                // here, not some steps later.
                if (vm->interrupted) {
                    SYNC_IP();
                    if (!pollSignals(vm)) {
                        goto handleError;
                    }
                }
                DISPATCH();
            }
            CASE(OP_FIELDS_END) {
                // The end of a field initializer: like a return, but it
                // leaves nothing, so what was set up under it (see
                // construct) goes on as if it had never run.
                closeUpvalues(vm, frame->slots);
                vm->exec.frameCount--;
                while (vm->exec.handlerCount > 0 && vm->exec.handlers[vm->exec.handlerCount - 1].frameCount > vm->exec.frameCount) {
                    vm->exec.handlerCount--;
                }
                vm->exec.stackTop = frame->slots;
                if (NOX_UNLIKELY(vm->exec.frameCount <= vm->returnStop)) {
                    goto returnStop;
                }
                LOAD_FRAME();
                DISPATCH();
            }
            CASE(OP_IS) {
                if (IS_STRING(PEEK1())) {
                    // The name of a kind of value, as `type` gives it. A
                    // name it never gives is a mistake, not a "no".
                    static const char *const kinds[] = {"nil", "bool", "number", "string", "function", "userdata", "list", "map",
                                                        "fiber", "range", "error", "class", "object", "module", NULL};
                    const char *name = AS_STRING(PEEK1())->chars;
                    const char *const *kind = kinds;
                    while (*kind != NULL && strcmp(*kind, name) != 0) {
                        kind++;
                    }
                    if (*kind == NULL || strlen(name) != (size_t)AS_STRING(PEEK1())->length) {
                        SYNC_IP(), noxRuntimeError(vm, "type", "'%s' is not the name of a type", name);
                        goto handleError;
                    }
                    bool is = strcmp(noxKindName(vm, -2), name) == 0;
                    DROP();
                    vm->exec.stackTop[-1] = BOOL_VAL(is);
                    DISPATCH();
                }
                if (!IS_CLASS(PEEK1())) {
                    SYNC_IP(), noxOperandError(vm, "The right side of 'is' must be a class or the name of a type", PEEK1(), 0, NULL);
                    goto handleError;
                }
                bool is = false;
                if (IS_OBJECT(PEEK2())) {
                    for (ObjMap *klass = AS_MAP(PEEK2())->parent; klass != NULL && !is; klass = klass->parent) {
                        is = klass == AS_MAP(PEEK1());
                    }
                }
                DROP();
                vm->exec.stackTop[-1] = BOOL_VAL(is);
                DISPATCH();
            }
            CASE(OP_IN) {
                Value value = PEEK2();
                Value container = PEEK1();
                bool found = false;
                if (IS_LIST(container)) {
                    ValueArray *items = &AS_LIST(container)->items;
                    for (int i = 0; i < items->count && !found; i++) {
                        found = noxValuesEqual(items->values[i], value);
                    }
                    if (!found && IS_OBJ(value) && HAS_OPERATORS(value)) {
                        // The `==` of its type may find an equal one.
                        SYNC_IP();
                        int index = noxFindInList(vm, AS_LIST(container), value, 0);
                        if (index == -2) {
                            goto handleError;
                        }
                        LOAD_FRAME();
                        found = index >= 0;
                    }
                } else if (IS_MAP(container)) {
                    Value ignored;
                    found = !IS_NIL(value) && noxIsValidMapKey(value) && noxMapGet(AS_MAP(container), value, &ignored);
                } else if (IS_STRING(container)) {
                    if (!IS_STRING(value)) {
                        SYNC_IP(), noxOperandError(vm, "Only a string can be looked for in a string", value, 1, "left operand");
                        goto handleError;
                    }
                    ObjString *whole = AS_STRING(container);
                    ObjString *piece = AS_STRING(value);
                    found = piece->length == 0;
                    for (int i = 0; !found && i + piece->length <= whole->length; i++) {
                        found = memcmp(whole->chars + i, piece->chars, (size_t)piece->length) == 0;
                    }
                } else if (IS_RANGE(container)) {
                    ObjRange *range = AS_RANGE(container);
                    if (IS_NUMBER(value)) {
                        double number = AS_NUMBER(value);
                        double steps = (number - range->start) / range->step;
                        bool inside = range->step > 0 ? (number >= range->start && number < range->end)
                                                      : (number <= range->start && number > range->end);
                        found = inside && steps == floor(steps);
                    }
                } else {
                    SYNC_IP(), noxOperandError(vm, "Can only look in lists, maps, strings and ranges", container, 0, "right operand");
                    goto handleError;
                }
                DROP();
                vm->exec.stackTop[-1] = BOOL_VAL(found);
                DISPATCH();
            }
            CASE(OP_CLOSURE) {
                ObjFunction *function = AS_FUNCTION(READ_CONSTANT());
                PUSH(OBJ_VAL(function));
                ObjClosure *closure = noxNewClosure(vm, function);
                DROP();
                PUSH(OBJ_VAL(closure));

                for (int i = 0; i < closure->upvalueCount; i++) {
                    uint8_t isLocal = READ_BYTE();
                    uint8_t index = READ_BYTE();

                    if (isLocal) {
                        closure->upvalues[i] = captureUpvalue(vm, slots + index);
                        noxBarrierObject(vm, closure->upvalues[i]);
                    } else {
                        closure->upvalues[i] = frame->closure->upvalues[index];
                        noxBarrierObject(vm, closure->upvalues[i]);
                    }
                }
                DISPATCH();
            }
            CASE(OP_YIELD) {
                if (vm->fiber == NULL) {
                    SYNC_IP(), noxRuntimeError(vm, "fiber", "Cannot yield outside of a fiber");
                    goto handleError;
                }
                if (baseFrame != 0) {
                    SYNC_IP(), noxRuntimeError(vm, "fiber", "Cannot yield across a native call");
                    goto handleError;
                }
                // The yielded value is on top; resumeFiber takes it.
                SYNC_IP();
                return RUN_YIELD;
            }
            CASE(OP_RETURN) {
                {
                    Value result = POP();
                    ObjString *module = frame->module;

                    closeUpvalues(vm, frame->slots);

                    vm->exec.frameCount--;
                    // Returning from inside try blocks leaves them.
                    while (vm->exec.handlerCount > 0 && vm->exec.handlers[vm->exec.handlerCount - 1].frameCount > vm->exec.frameCount) {
                        vm->exec.handlerCount--;
                    }
                    vm->exec.stackTop = frame->slots;
                    PUSH(result);

                    // A module's top level finished: remember what it returned,
                    // shared by every script that imports it, so closed as a
                    // registered module is. The result is on the stack while
                    // the table grows.
                    if (module != NULL) {
                        noxTableSet(vm, &vm->modules, module, result);
                        if (IS_MAP(result) && AS_MAP(result)->kind == MAP_PLAIN && AS_MAP(result)->parent == NULL) {
                            AS_MAP(result)->kind = MAP_MODULE;
                        }
                    }

                    // One comparison for both: this run is over, or the frame
                    // going on is one the collector took for untouched.
                    if (NOX_UNLIKELY(vm->exec.frameCount <= vm->returnStop)) {
                        goto returnStop;
                    }
                }

            returnResume:
                LOAD_FRAME();
                DISPATCH();
            }
        }
    }

returnStop:
    // Off the fast path: this run is over, or the frame going on is one
    // the collector took for untouched.
    noxStackUnwound(vm);
    if (vm->exec.frameCount == baseFrame) {
        return NOX_OK;
    }
    goto returnResume;

handleError:
    // A native that called nox_yield "fails" to get here from wherever it
    // was called. It was called from this loop and this loop runs the fiber
    // (callNative checked), the frame's ip is past the call, and what the
    // fiber yields is on top of the stack, where the value it is resumed
    // with will be: just as OP_YIELD leaves things.
    if (vm->yielding) {
        vm->yielding = false;
        return RUN_YIELD;
    }

    // Resume at the innermost try block, if it was entered by this run: one
    // further out belongs to an outer run, reached once the natives between
    // them return.
    if (!vm->uncatchable && vm->exec.handlerCount > 0 && vm->exec.handlers[vm->exec.handlerCount - 1].frameCount > baseFrame) {
        TryHandler *handler = &vm->exec.handlers[--vm->exec.handlerCount];
        closeUpvalues(vm, vm->exec.stack + handler->stackSlot);
        vm->exec.frameCount = handler->frameCount;
        noxStackUnwound(vm);
        vm->exec.stackTop = vm->exec.stack + handler->stackSlot;
        vm->exec.frames[vm->exec.frameCount - 1].ip = handler->ip;
        LOAD_FRAME();

        Value error = vm->errorValue;
        vm->errorValue = NIL_VAL;
        vm->errorState = ERROR_NONE;
        PUSH(error);
        goto dispatch;
    }

    return NOX_RUNTIME_ERROR;

#undef DISPATCH
#undef CASE
#undef LOAD_FRAME
#undef SYNC_IP
#undef IS_HIDDEN
#undef READ_STRING
#undef READ_CONSTANT
#undef READ_SHORT
#undef READ_BYTE
#undef PEEKN
#undef PEEK2
#undef PEEK1
#undef DROP
#undef POP
#undef PUSH

    return NOX_OK;
}

#if NOX_COMPUTED_GOTO
    #pragma GCC diagnostic pop
#endif

// Runs until the frame count drops back to [baseFrame]. Runs nest when a
// native function calls back into a script; each has its own stopping point.
static NoxResult run(VM *vm, int baseFrame) {
    int outerBase = vm->runBase;
    vm->runBase = baseFrame;
    noxStackUnwound(vm);

    NoxResult result = runLoop(vm, baseFrame);

    vm->runBase = outerBase;
    noxStackUnwound(vm);
    return result;
}

/* Interpreter */

NoxResult noxCall(VM *vm, int argCount) {
    bool ready = true;
    if (vm->nativeDepth == 0) {
        // No script runs without the reserve that lets it be stopped when
        // memory runs out.
        ready = noxAcquireReserve(vm);
        vm->memoryFailed = false;
        vm->errorState = ERROR_NONE;
        vm->errorValue = NIL_VAL;
        vm->errorHasValue = false;
        vm->lastError = NIL_VAL;
        vm->uncatchable = false;
        // A heap over its limit is noticed again by the next allocation;
        // the flag may be left from the error that stopped the last call.
        vm->heapExceeded = false;
        // Every call the host makes gets the whole step limit.
        vm->stepsLeft = vm->stepLimit;
        vm->poll = NOX_POLL_INTERVAL;
    }

    int calleeSlot = (int)(vm->exec.stackTop - vm->exec.stack) - argCount - 1;
    int baseFrame = vm->exec.frameCount;
    int savedApiStart = vm->exec.apiStart;

    bool ok = false;
    if (!ready) {
        noxStopScript(vm, "memory", "Out of memory");
    } else {
        ok = callValue(vm, vm->exec.stack[calleeSlot], argCount);
        if (ok && vm->exec.frameCount > baseFrame) {
            ok = run(vm, baseFrame) == NOX_OK;
        }
    }

    if (!ok) {
        // Unwind everything this call started.
        closeUpvalues(vm, vm->exec.stack + calleeSlot);
        vm->exec.frameCount = baseFrame;
        noxStackUnwound(vm);
        vm->exec.stackTop = vm->exec.stack + calleeSlot;
        while (vm->exec.handlerCount > 0 && vm->exec.handlers[vm->exec.handlerCount - 1].frameCount > baseFrame) {
            vm->exec.handlerCount--;
        }
        vm->exec.apiStart = savedApiStart;

        // Inside a native function the error keeps unwinding once the native
        // returns; at the top level it ends here.
        if (vm->nativeDepth > 0) {
            vm->errorState = ERROR_RAISED;
        } else {
            // Keep the error for the host to look at (nox_get_error).
            vm->lastError = vm->errorValue;
            vm->errorState = ERROR_NONE;
            vm->errorValue = NIL_VAL;
            vm->uncatchable = false;
            // What the script held is garbage now: take the reserve back
            // for whatever the host does next.
            noxAcquireReserve(vm);
        }
        return NOX_RUNTIME_ERROR;
    }

    return NOX_OK;
}

// Compiles [source] and pushes it as a function of no arguments.
NoxResult noxLoad(VM *vm, const char *identifier, const char *source) {
    // Reserve room up front, so that pushing the compiled function cannot
    // allocate (and collect it) before it is on the stack.
    if (!noxEnsureStack(vm, 2)) {
        return NOX_RUNTIME_ERROR;
    }

    if (vm->nativeDepth == 0) {
        // Without the reserve there is nothing to compile on: the compiler
        // gives up at once.
        vm->memoryFailed = !noxAcquireReserve(vm);
    }
    ObjFunction *function = noxCompile(vm, identifier, source);
    if (function == NULL) {
        if (vm->nativeDepth == 0 && vm->memoryFailed) {
            // Out of memory while compiling; what was compiled is garbage.
            vm->memoryFailed = false;
            noxAcquireReserve(vm);
        }
        return NOX_SYNTAX_ERROR;
    }

    *vm->exec.stackTop++ = OBJ_VAL(function);
    ObjClosure *closure = noxNewClosure(vm, function);
    vm->exec.stackTop[-1] = OBJ_VAL(closure);

    return NOX_OK;
}

NoxResult noxInterpret(VM *vm, const char *identifier, const char *source) {
    NoxResult result = noxLoad(vm, identifier, source);
    if (result != NOX_OK) {
        return result;
    }

    result = noxCall(vm, 0);
    if (result == NOX_OK) {
        vm->exec.stackTop--;  // The script's return value.
    }

    return result;
}

/* Debugging */

// Runs [look] on an empty stack window above everything the script has,
// as a hook: it may look around with the API but runs no script.
void noxWithWindow(VM *vm, void (*look)(VM *vm, void *data), void *data) {
    int top = (int)(vm->exec.stackTop - vm->exec.stack);
    int savedApiStart = vm->exec.apiStart;
    vm->exec.apiStart = top;
    vm->inHook = true;
    look(vm, data);
    vm->inHook = false;
    vm->exec.stackTop = vm->exec.stack + top;
    vm->exec.apiStart = savedApiStart;
}

typedef struct {
    int event;
    int line;
} HookCall;

static void callHook(VM *vm, void *data) {
    HookCall *call = (HookCall *)data;
    vm->hook(vm, call->event, call->line);
}

// Reports [event] to the hook of nox_set_hook, with the line the innermost
// function is at: its ip has just been noted.
void noxRunHook(VM *vm, int event) {
    if (vm->inHook) {
        return;
    }
    CallFrame *frame = &vm->exec.frames[vm->exec.frameCount - 1];
    Chunk *chunk = &frame->closure->function->chunk;
    HookCall call = {event, noxChunkLine(chunk, (int)(frame->ip - chunk->code.values) - 1)};
    noxWithWindow(vm, callHook, &call);
}

void nox_set_hook(NoxVM *vm, NoxHookFn hook, int mask) {
    mask &= NOX_HOOK_CALL | NOX_HOOK_RETURN | NOX_HOOK_LINE | NOX_HOOK_ERROR;
    if (hook == NULL || mask == 0) {
        hook = NULL;
        mask = 0;
    }
    vm->hook = hook;
    vm->hookMask = mask;
}

void nox_set_debug(NoxVM *vm, bool on) {
    vm->debugMarks = on;
}

// The frame [level] calls up from the innermost one, or NULL.
static CallFrame *frameAt(VM *vm, int level) {
    if (level < 0 || level >= vm->exec.frameCount) {
        return NULL;
    }
    return &vm->exec.frames[vm->exec.frameCount - 1 - level];
}

// Where in its code a frame is: at the instruction being run.
static int frameOffset(CallFrame *frame) {
    int offset = (int)(frame->ip - frame->closure->function->chunk.code.values);
    return offset > 0 ? offset - 1 : 0;
}

bool nox_get_frame(NoxVM *vm, int level, NoxFrame *out) {
    CallFrame *frame = frameAt(vm, level);
    if (frame == NULL) {
        return false;
    }
    ObjFunction *function = frame->closure->function;
    out->function = function->identifier != NULL ? function->identifier->chars : "?";
    out->module = function->module != NULL ? function->module->chars : out->function;
    out->line = noxChunkLine(&function->chunk, frameOffset(frame));
    out->start = function->topLevel ? 0 : noxChunkLine(&function->chunk, 0);
    return true;
}

// The [index]th local variable in scope where [frame] is, or NULL.
static LocalInfo *localAt(CallFrame *frame, int index) {
    Chunk *chunk = &frame->closure->function->chunk;
    int offset = frameOffset(frame);
    for (int i = 0; i < chunk->localCount; i++) {
        LocalInfo *local = &chunk->locals[i];
        if (local->start <= offset && offset < local->end && index-- == 0) {
            return local;
        }
    }
    return NULL;
}

const char *nox_get_local(NoxVM *vm, int level, int index) {
    CallFrame *frame = frameAt(vm, level);
    LocalInfo *local = frame != NULL && index >= 0 ? localAt(frame, index) : NULL;
    if (local == NULL || !noxEnsureStack(vm, 1)) {
        return NULL;
    }
    // Growing the stack moves it: read the frame again.
    frame = frameAt(vm, level);
    *vm->exec.stackTop++ = frame->slots[local->slot];
    return local->name->chars;
}

bool nox_set_local(NoxVM *vm, int level, int index) {
    if (vm->exec.stackTop - vm->exec.stack <= vm->exec.apiStart) {
        return false;
    }
    CallFrame *frame = frameAt(vm, level);
    LocalInfo *local = frame != NULL && index >= 0 ? localAt(frame, index) : NULL;
    Value value = *--vm->exec.stackTop;
    if (local == NULL) {
        return false;
    }
    frame->slots[local->slot] = value;
    return true;
}
