#include "vm.h"

#include <limits.h>
#include <math.h>

#include "check.h"
#include "debugger.h"
#include "fmath.h"
#include "memory.h"
#include "number.h"
#include "profile.h"

#ifdef DEBUG
    #include "debug.h"
#endif

/* VM */

static void resetStack(VM *vm) {
    vm->stackTop = vm->stack;
    vm->frameCount = 0;
    vm->handlerCount = 0;
    // Keep track of open upvalues (the ones that are still on the stack).
    vm->upvalues = NULL;
}

// Whether a C function was called from the frame [index] of the stack
// that [fiber] runs on (NULL for the main one): the next such call below
// [from], innermost first, or -1.
static int nativeCalledFrom(VM *vm, ObjFiber *fiber, int index, int from) {
    for (int i = from - 1; i >= 0; i--) {
        if (vm->nativeCalls[i].fiber == fiber && vm->nativeCalls[i].frameCount == index + 1) {
            return i;
        }
    }
    return -1;
}

// Write the trace of one stack into [out], innermost first, and return how
// many lines it has; a NULL [out] only counts them. A C function that is
// waiting for a function it called shows as a line of its own.
static int traceFrames(VM *vm, ObjFiber *fiber, CallFrame *frames, int frameCount, ErrorFrame *out) {
    int count = 0;
    for (int i = frameCount - 1; i >= 0; i--) {
        // Deep recursion would give thousands of identical lines: keep only
        // the innermost and outermost frames.
        if (frameCount > 20 && i == frameCount - 11) {
            if (out != NULL) {
                out[count].function = NULL;
                out[count].native = NULL;
                out[count].line = frameCount - 20;
            }
            count++;
            i = 10;
        }

        for (int call = nativeCalledFrom(vm, fiber, i, vm->nativeCallCount); call >= 0; call = nativeCalledFrom(vm, fiber, i, call)) {
            if (out != NULL) {
                ObjNative *native = vm->nativeCalls[call].native;
                noxBarrierObject(vm, native);
                out[count].function = NULL;
                out[count].native = native;
                out[count].line = 0;
            }
            count++;
        }

        if (out != NULL) {
            ObjFunction *function = frames[i].closure->function;
            noxBarrierObject(vm, function);
            out[count].function = function;
            out[count].native = NULL;
            // -1 because the IP is sitting on the next instruction to be
            // executed. A frame that has not run anything yet is on its
            // first: making an object sets up the frame of init and those
            // of the field initializers before the first of them runs.
            ptrdiff_t offset = frames[i].ip - function->chunk.code.values;
            out[count].line = noxChunkLine(&function->chunk, offset > 0 ? (int)offset - 1 : 0);
        }
        count++;
    }
    return count;
}

// The running fiber's frames, then those of whoever resumed it.
static int traceAll(VM *vm, ErrorFrame *out) {
    int count = traceFrames(vm, vm->fiber, vm->frames, vm->frameCount, out);
    for (ObjFiber *fiber = vm->fiber; fiber != NULL; fiber = fiber->caller) {
        ExecState *caller = fiber->caller != NULL ? &fiber->caller->state : &vm->mainState;
        count += traceFrames(vm, fiber->caller, caller->frames, caller->frameCount, out != NULL ? out + count : NULL);
    }
    return count;
}

// One line of a reported stack trace: a function and the script or module
// it is in, a C function, or a note that frames were left out.
static void reportTraceLine(VM *vm, ErrorFrame *frame) {
    if (frame->native != NULL) {
        vm->config.error(vm, NOX_ERROR_TRACE, frame->native->identifier->chars, 0, "");
    } else if (frame->function == NULL) {
        char buffer[64];
        snprintf(buffer, sizeof(buffer), "... %d more frames ...", frame->line);
        vm->config.error(vm, NOX_ERROR_TRACE, NULL, -1, buffer);
    } else {
        vm->config.error(vm, NOX_ERROR_TRACE, frame->function->identifier->chars, frame->line, frame->function->module->chars);
    }
}

// The slots of vm->errorRoots, which keep the pieces of an error (or of the
// trace list made from one) alive while it is put together: any allocation
// may collect.
enum { ROOT_KIND, ROOT_MESSAGE, ROOT_VALUE, ROOT_KEY, ROOT_TRACE, ROOT_ENTRY };

static void clearErrorRoots(VM *vm) {
    for (int i = 0; i < NOX_ERROR_ROOTS; i++) {
        vm->errorRoots[i] = NIL_VAL;
    }
}

// A new error value of [kind] with [message], carrying [value] (what was
// given to error(), or nil) and the trace of where the VM is now. It is
// left in vm->errorValue, for a try's else block.
static void makeError(VM *vm, const char *kind, ObjString *message, Value value) {
    vm->errorRoots[ROOT_MESSAGE] = OBJ_VAL(message);
    vm->errorRoots[ROOT_VALUE] = value;
    ObjString *kindString = noxCopyString(vm, kind, (int)strlen(kind));
    vm->errorRoots[ROOT_KIND] = OBJ_VAL(kindString);

    ObjError *error = noxNewError(vm, kindString, message, value);
    vm->errorValue = OBJ_VAL(error);

    // The frames are plain memory: filling them in cannot collect.
    noxErrorReserveFrames(vm, error, traceAll(vm, NULL));
    error->frameCount = traceAll(vm, error->frames);

    clearErrorRoots(vm);
}

// map[name] = value. The map must be reachable.
static void setField(VM *vm, ObjMap *map, const char *name, Value value) {
    vm->errorRoots[ROOT_VALUE] = value;
    Value key = OBJ_VAL(noxCopyString(vm, name, (int)strlen(name)));
    vm->errorRoots[ROOT_KEY] = key;
    noxMapSet(vm, map, key, value);
}

// What `error.trace` gives: a list of [name = function, module = script or
// module, line = number], innermost first, where a long run of frames is
// [skipped = count].
static Value errorTrace(VM *vm, ObjError *error) {
    ObjList *trace = noxNewList(vm);
    vm->errorRoots[ROOT_TRACE] = OBJ_VAL(trace);
    for (int i = 0; i < error->frameCount; i++) {
        ErrorFrame *frame = &error->frames[i];
        ObjMap *entry = noxNewMap(vm);
        vm->errorRoots[ROOT_ENTRY] = OBJ_VAL(entry);
        if (frame->native != NULL) {
            setField(vm, entry, "name", OBJ_VAL(frame->native->identifier));
            setField(vm, entry, "native", BOOL_VAL(true));
        } else if (frame->function == NULL) {
            setField(vm, entry, "skipped", NUMBER_VAL(frame->line));
        } else {
            setField(vm, entry, "name", OBJ_VAL(frame->function->identifier));
            setField(vm, entry, "module", OBJ_VAL(frame->function->module));
            setField(vm, entry, "line", NUMBER_VAL(frame->line));
        }
        noxWriteValueArray(vm, &trace->items, OBJ_VAL(entry));
    }
    clearErrorRoots(vm);
    return OBJ_VAL(trace);
}

// The field [name] of an error: kind, message, value, line or trace. Any
// other name gives nil, as a missing key of a map does.
static Value errorField(VM *vm, ObjError *error, ObjString *name) {
    if (strcmp(name->chars, "kind") == 0) {
        return OBJ_VAL(error->kind);
    }
    if (strcmp(name->chars, "message") == 0) {
        return OBJ_VAL(error->message);
    }
    if (strcmp(name->chars, "value") == 0) {
        return error->value;
    }
    if (strcmp(name->chars, "line") == 0) {
        // Of the innermost function written in Nox.
        for (int i = 0; i < error->frameCount; i++) {
            if (error->frames[i].function != NULL) {
                return NUMBER_VAL(error->frames[i].line);
            }
            if (error->frames[i].native == NULL) {
                break;
            }
        }
        return NIL_VAL;
    }
    if (strcmp(name->chars, "trace") == 0) {
        return errorTrace(vm, error);
    }
    return NIL_VAL;
}

// Whether a try block will catch the error being raised. Nothing catches
// an error the host stops the script with (see pollSignals).
static bool isCaught(VM *vm) {
    return !vm->uncatchable && vm->handlerCount + vm->outerHandlers > 0;
}

static void runHook(VM *vm, int event);
static void withWindow(VM *vm, void (*look)(VM *vm, void *data), void *data);
static void writeReport(VM *vm, void *data) {
    (void)data;
    noxWriteReport(vm);
}

// Report an uncaught error through the error callback: the message, then
// the stack trace of where it was raised. The hook hears of it first
// (NOX_HOOK_ERROR), with the stack still as it was, and nox_get_error
// gives it the error.
static void reportError(VM *vm, ObjError *error) {
    if (vm->reporting && !vm->uncatchable && vm->frameCount > 0) {
        vm->lastError = OBJ_VAL(error);
        withWindow(vm, writeReport, NULL);
    }
    if ((vm->hookMask & NOX_HOOK_ERROR) && !vm->uncatchable && vm->frameCount > 0) {
        vm->lastError = OBJ_VAL(error);
        runHook(vm, NOX_HOOK_ERROR);
    }
    char buffer[sizeof(vm->errorMessage) + 2];
    int length = error->message->length;
    if (length > (int)sizeof(buffer) - 2) {
        length = (int)sizeof(buffer) - 2;
    }
    memcpy(buffer, error->message->chars, (size_t)length);
    if (length > 0 && buffer[length - 1] == '.') {
        length--;
    }
    buffer[length] = '.';
    buffer[length + 1] = '\0';

    // The kind travels where a syntax error has the name of its script.
    vm->config.error(vm, NOX_ERROR_RUNTIME, error->kind != NULL ? error->kind->chars : NULL, -1, buffer);

    for (int i = 0; i < error->frameCount; i++) {
        reportTraceLine(vm, &error->frames[i]);
    }
}

// Raise a runtime error of the given [kind] ("type", "index", ...; see
// docs/language.md). It becomes an error value in vm->errorValue: for the
// else block of the try that catches it, or else for the host
// (nox_get_error), in which case it is reported with its stack trace
// through the error callback too. The stack is unwound later, by whoever
// started running code (see noxCall).
static void runtimeError(VM *vm, const char *kind, const char *message, ...) {
    char buffer[sizeof(vm->errorMessage)];

    va_list args;
    va_start(args, message);
    int length = vsnprintf(buffer, sizeof(buffer), message, args);
    va_end(args);

    if (length < 0) {
        length = 0;
    } else if (length > (int)sizeof(buffer) - 1) {
        length = (int)sizeof(buffer) - 1;
    }

    vm->errorValue = NIL_VAL;
    makeError(vm, kind, noxCopyString(vm, buffer, length), NIL_VAL);
    if (!isCaught(vm)) {
        reportError(vm, AS_ERROR(vm->errorValue));
    }
    vm->errorState = ERROR_RAISED;
}

// Raise [value] as an error of [kind] (from error() or nox_raise). An error
// value, caught earlier, is raised again as it is and keeps its kind and
// trace. Anything else becomes the `value` of a new error whose message is
// the value's string form.
static void raiseValue(VM *vm, Value value, const char *kind) {
    vm->errorValue = value;  // Also keeps it alive while it is stringified.

    if (!IS_ERROR(value)) {
        ObjString *message = noxStringifyValue(vm, value);
        if (message == NULL) {
            message = noxCopyString(vm, "Error value too large to show", 29);
        }
        vm->errorRoots[ROOT_MESSAGE] = OBJ_VAL(message);
        makeError(vm, kind, message, value);
    }
    if (!isCaught(vm)) {
        reportError(vm, AS_ERROR(vm->errorValue));
    }
    vm->errorState = ERROR_RAISED;
}

// How many loop iterations and calls pass between two looks at what the
// host asked for. The interpreter only counts down in between.
#define NOX_POLL_INTERVAL 1024

// Stop the script with an error that no try block catches.
static void stopScript(VM *vm, const char *kind, const char *message) {
    vm->uncatchable = true;
    runtimeError(vm, kind, "%s", message);
}

// Called every NOX_POLL_INTERVAL loop iterations and calls: stops the
// script when the host interrupted it, when it used up its steps or when
// the heap is over its limit. Returns false when it raised that error.
static bool pollSignals(VM *vm) {
    vm->poll = NOX_POLL_INTERVAL;

    if (vm->interrupted) {
        vm->interrupted = 0;
        stopScript(vm, "interrupt", "Interrupted");
        return false;
    }
    if (vm->memoryFailed) {
        // The script has been running on the reserve since the allocator
        // failed. What it frees as it unwinds is what the error is made of.
        vm->memoryFailed = false;
        stopScript(vm, "memory", "Out of memory");
        return false;
    }
    if (vm->heapExceeded) {
        vm->heapExceeded = false;
        stopScript(vm, "memory", "Out of memory: the heap limit was reached");
        return false;
    }
    if (vm->stepLimit > 0) {
        vm->stepsLeft -= NOX_POLL_INTERVAL;
        if (vm->stepsLeft <= 0) {
            stopScript(vm, "interrupt", "Step limit reached");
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
        runtimeError(vm, "memory", "%s", noxOutOfMemory);
        return false;
    }
    vm->config.reallocate(probe, 0, vm->config.userData);
    return true;
}

bool noxEnsureStack(VM *vm, int needed) {
    int used = (int)(vm->stackTop - vm->stack);
    if (used + needed <= vm->stackCapacity) {
        return true;
    }

    if (used + needed > NOX_STACK_MAX) {
        runtimeError(vm, "overflow", "Stack overflow");
        return false;
    }

    int capacity = vm->stackCapacity;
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
    uintptr_t oldStack = (uintptr_t)vm->stack;
    vm->stack = (Value *)growStack(vm, vm->stack, sizeof(Value) * vm->stackCapacity, sizeof(Value) * capacity);
    vm->stackCapacity = capacity;

#define REBASE(pointer) (vm->stack + (((uintptr_t)(pointer) - oldStack) / sizeof(Value)))
    vm->stackTop = REBASE(vm->stackTop);
    for (int i = 0; i < vm->frameCount; i++) {
        vm->frames[i].slots = REBASE(vm->frames[i].slots);
    }
    for (ObjUpvalue *upvalue = vm->upvalues; upvalue != NULL; upvalue = upvalue->next) {
        upvalue->location = REBASE(upvalue->location);
    }
#undef REBASE

    return true;
}

static bool callNative(VM *vm, ObjNative *native, int argCount) {
    if (argCount < native->minArgs || (native->maxArgs >= 0 && argCount > native->maxArgs)) {
        const char *name = native->identifier->chars;
        if (native->minArgs == native->maxArgs) {
            runtimeError(vm, "arity", "Expect %d argument%s to '%s' but got %d", native->minArgs, native->minArgs == 1 ? "" : "s", name, argCount);
        } else if (native->maxArgs < 0) {
            runtimeError(vm, "arity", "Expect at least %d argument%s to '%s' but got %d", native->minArgs, native->minArgs == 1 ? "" : "s", name, argCount);
        } else {
            runtimeError(vm, "arity", "Expect %d to %d arguments to '%s' but got %d", native->minArgs, native->maxArgs, name, argCount);
        }
        return false;
    }

    if (vm->nativeDepth >= NOX_MAX_NATIVE_DEPTH) {
        runtimeError(vm, "overflow", "Too many nested native calls");
        return false;
    }

    if (!noxEnsureStack(vm, NOX_MIN_STACK)) {
        return false;
    }

    // The native's window starts at its first argument. Use offsets, not
    // pointers: the native may grow (and so move) the stack.
    int calleeSlot = (int)(vm->stackTop - vm->stack) - argCount - 1;
    int savedApiStart = vm->apiStart;
    ObjNative *savedNative = vm->native;

    vm->apiStart = calleeSlot + 1;
    vm->native = native;
    vm->nativeDepth++;
    // For stack traces: who called, and from where.
    NativeCall *call = &vm->nativeCalls[vm->nativeCallCount++];
    call->native = native;
    call->fiber = vm->fiber;
    call->frameCount = vm->frameCount;

    int results = native->function(vm, argCount);

    vm->nativeCallCount--;
    vm->nativeDepth--;
    vm->native = savedNative;
    vm->apiStart = savedApiStart;

    if (vm->errorState != ERROR_NONE) {
        vm->yieldPending = false;  // The error comes first.
    }
    if (vm->errorState == ERROR_PENDING) {
        if (vm->errorHasValue) {
            vm->errorHasValue = false;
            raiseValue(vm, vm->errorValue, vm->errorKind);
        } else {
            runtimeError(vm, vm->errorKind, "%s", vm->errorMessage);
        }
        return false;
    }
    if (vm->errorState == ERROR_RAISED) {
        // A nox_call inside the native failed and was already reported.
        return false;
    }

    Value result = results > 0 && vm->stackTop > vm->stack + calleeSlot + 1 ? vm->stackTop[-1] : NIL_VAL;
    vm->stackTop = vm->stack + calleeSlot;

    if (vm->yieldPending) {
        // nox_yield: the result is what the fiber yields, and the value it
        // is resumed with will take its place as the result of this call.
        // Only the interpreter loop that runs the fiber can suspend it, so
        // the native must have been called straight from there.
        vm->yieldPending = false;
        if (vm->fiber == NULL) {
            runtimeError(vm, "fiber", "Cannot yield outside of a fiber");
            return false;
        }
        if (vm->nativeDepth != vm->fiberDepth) {
            runtimeError(vm, "fiber", "Cannot yield across a native call");
            return false;
        }
        *vm->stackTop++ = result;
        vm->yielding = true;
        return false;  // Not an error: see handleError.
    }

    *vm->stackTop++ = result;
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

static void saveState(VM *vm, ExecState *state) {
    state->frames = vm->frames;
    state->frameCount = vm->frameCount;
    state->frameCapacity = vm->frameCapacity;
    state->stack = vm->stack;
    state->stackTop = vm->stackTop;
    state->stackCapacity = vm->stackCapacity;
    state->upvalues = vm->upvalues;
    state->handlers = vm->handlers;
    state->handlerCount = vm->handlerCount;
    state->handlerCapacity = vm->handlerCapacity;
    state->apiStart = vm->apiStart;
}

static void loadState(VM *vm, ExecState *state) {
    vm->frames = state->frames;
    vm->frameCount = state->frameCount;
    vm->frameCapacity = state->frameCapacity;
    vm->stack = state->stack;
    vm->stackTop = state->stackTop;
    vm->stackCapacity = state->stackCapacity;
    vm->upvalues = state->upvalues;
    vm->handlers = state->handlers;
    vm->handlerCount = state->handlerCount;
    vm->handlerCapacity = state->handlerCapacity;
    vm->apiStart = state->apiStart;
    noxStackSwitched(vm);  // Another stack: the collector starts it afresh.
}

#define FIBER_STACK_INITIAL  32
#define FIBER_FRAMES_INITIAL 4

ObjFiber *noxNewFiber(VM *vm, ObjClosure *closure) {
    ObjFiber *fiber = (ObjFiber *)noxAllocateObject(vm, sizeof(ObjFiber), OBJ_FIBER);
    fiber->closure = closure;
    fiber->status = FIBER_NEW;
    fiber->caller = NULL;
    fiber->scanned = 0;

    // Raw allocations: they never collect, so the half-made fiber is safe.
    ExecState *state = &fiber->state;
    state->stack = (Value *)growStack(vm, NULL, 0, sizeof(Value) * FIBER_STACK_INITIAL);
    state->stackTop = state->stack;
    state->stackCapacity = FIBER_STACK_INITIAL;
    state->frames = (CallFrame *)growStack(vm, NULL, 0, sizeof(CallFrame) * FIBER_FRAMES_INITIAL);
    state->frameCount = 0;
    state->frameCapacity = FIBER_FRAMES_INITIAL;
    state->upvalues = NULL;
    state->handlers = NULL;
    state->handlerCount = 0;
    state->handlerCapacity = 0;
    state->apiStart = 0;
    return fiber;
}

void noxFreeExecState(VM *vm, ExecState *state) {
    growStack(vm, state->stack, sizeof(Value) * state->stackCapacity, 0);
    growStack(vm, state->frames, sizeof(CallFrame) * state->frameCapacity, 0);
    growStack(vm, state->handlers, sizeof(TryHandler) * state->handlerCapacity, 0);
    state->stack = state->stackTop = NULL;
    state->frames = NULL;
    state->handlers = NULL;
    state->stackCapacity = state->frameCapacity = state->handlerCapacity = 0;
}

// How an error message refers to a value: "nil", "a string", "a list".
static const char *describeType(Value value) {
    if (IS_NUMBER(value)) {
        return "a number";
    }
    if (IS_BOOL(value)) {
        return "a bool";
    }
    if (!IS_OBJ(value)) {
        return "nil";
    }
    switch (OBJ_TYPE(value)) {
        case OBJ_STRING:
            return "a string";
        case OBJ_USERDATA:
            return "a userdata";
        case OBJ_LIST:
            return "a list";
        case OBJ_MAP:
            return AS_MAP(value)->kind == MAP_CLASS ? "a class" : AS_MAP(value)->kind == MAP_OBJECT ? "an object" : AS_MAP(value)->kind == MAP_MODULE ? "a module" : "a map";
        case OBJ_FIBER:
            return "a fiber";
        case OBJ_RANGE:
            return "a range";
        case OBJ_ERROR:
            return "an error";
        default:
            return "a function";
    }
}

// Whether two values are the very same one: the same object, not just equal.
static bool valuesIdentical(Value a, Value b) {
    if (IS_OBJ(a) && IS_OBJ(b)) {
        return AS_OBJ(a) == AS_OBJ(b);
    }
    return !IS_OBJ(a) && !IS_OBJ(b) && noxValuesEqual(a, b);
}

static bool isSimplePush(uint8_t op) {
    return op == OP_CONSTANT || op == OP_NIL || op == OP_TRUE || op == OP_FALSE || op == OP_GET_LOCAL ||
           op == OP_GET_UPVALUE || op == OP_GET_GLOBAL;
}

// Finds the variable or field that the offending value of a failed
// instruction was read from, to name it in the error message. [value] is
// that operand and [depth] how far it is below the top of the stack. Writes
// something like "local 'count'" to [out] and returns true, or returns false
// when the value came from anything more complicated than a variable or a
// field. Only runs when an error is being reported.
//
// It looks at the instructions before the failed one: the operands above the
// value must each be a single push, and the instruction before those is what
// produced the value. Nothing may jump into the middle of that sequence, and
// a variable must still hold the value, so a name is never a guess.
static bool describeOrigin(VM *vm, Value value, int depth, char *out, size_t size) {
    if (vm->frameCount == 0) {
        return false;
    }

    CallFrame *frame = &vm->frames[vm->frameCount - 1];
    Chunk *chunk = &frame->closure->function->chunk;
    uint8_t *code = chunk->code.values;
    int errorOffset = (int)(frame->ip - code);

    // The starts of the instructions before the point of the error (the last
    // of them is the failed one), and the last place a jump lands before it.
    enum { WINDOW = 20 };
    int starts[WINDOW];
    int count = 0;
    int lastTarget = -1;

    for (int offset = 0; offset < chunk->code.count;) {
        int next = noxNextInstruction(chunk, offset);
        if (offset < errorOffset) {
            starts[count++ % WINDOW] = offset;
        }

        int target = -1;
        switch (code[offset]) {
            case OP_JUMP:
            case OP_JUMP_IF_FALSE:
            case OP_JUMP_IF_GIVEN:
            case OP_AND:
            case OP_OR:
            case OP_TRY:
                target = next + ((code[offset + 1] << 8) | code[offset + 2]);
                break;
            case OP_LOOP:
                target = next - ((code[offset + 1] << 8) | code[offset + 2]);
                break;
            case OP_FOR_ITER:
                target = next + ((code[offset + 3] << 8) | code[offset + 4]);
                break;
            default:
                break;
        }
        if (target < errorOffset && target > lastTarget) {
            lastTarget = target;
        }

        offset = next;
    }

    // starts[count - 1] is the failed instruction; the producer is depth + 1
    // instructions before it, and one more may be the constant of a field.
    if (count < depth + 2 || depth + 3 > WINDOW) {
        return false;
    }
#define START(back) (starts[(count - 1 - (back)) % WINDOW])
    for (int i = 1; i <= depth; i++) {
        if (!isSimplePush(code[START(i)])) {
            return false;
        }
    }

    int producer = START(depth + 1);
    if (code[producer] == OP_DUP && count >= depth + 3) {
        // `m.a += 1` copies the receiver: what made the original made this.
        producer = START(depth + 2);
    }
    if (lastTarget > producer) {
        return false;
    }

    switch (code[producer]) {
        case OP_GET_LOCAL: {
            int slot = code[producer + 1];
            ObjString *name = noxLocalName(chunk, slot, producer);
            if (name == NULL || !valuesIdentical(frame->slots[slot], value)) {
                return false;
            }
            snprintf(out, size, "local '%s'", name->chars);
            return true;
        }
        case OP_GET_UPVALUE: {
            int index = code[producer + 1];
            ObjString *name = noxUpvalueName(chunk, index);
            if (name == NULL || !valuesIdentical(*frame->closure->upvalues[index]->location, value)) {
                return false;
            }
            snprintf(out, size, "upvalue '%s'", name->chars);
            return true;
        }
        case OP_GET_GLOBAL: {
            int slot = (code[producer + 1] << 8) | code[producer + 2];
            if (!valuesIdentical(vm->globalValues.values[slot], value)) {
                return false;
            }
            snprintf(out, size, "global '%s'", AS_STRING(vm->globalNames.values[slot])->chars);
            return true;
        }
        case OP_GET_FIELD: {
            // x.name: the key is the operand.
            Value constant = chunk->constants.values[(code[producer + 1] << 8) | code[producer + 2]];
            snprintf(out, size, "field '%s'", AS_STRING(constant)->chars);
            return true;
        }
        case OP_GET_GUARDED:
        case OP_GET_INDEX: {
            // x.name and x["name"]: the key is a string constant.
            if (count < depth + 3) {
                return false;
            }
            int key = START(depth + 2);
            if (code[key] != OP_CONSTANT || lastTarget > key) {
                return false;
            }
            Value constant = chunk->constants.values[(code[key + 1] << 8) | code[key + 2]];
            if (!IS_STRING(constant)) {
                return false;
            }
            snprintf(out, size, "field '%s'", AS_STRING(constant)->chars);
            return true;
        }
        default:
            return false;
    }
#undef START
}

// Reports that the operand [value], [depth] values below the top of the
// stack, has the wrong type: "<message> (local 'x' is nil)". [role] names
// the operand when where it came from is not known: "<message> (left operand
// is nil)", or with a NULL role "<message> (got nil)".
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

static void operandError(VM *vm, const char *message, Value value, int depth, const char *role) {
    char origin[160];
    if (describeOrigin(vm, value, depth, origin, sizeof(origin))) {
        runtimeError(vm, "type", "%s (%s is %s)", message, origin, describeType(value));
    } else if (role != NULL) {
        runtimeError(vm, "type", "%s (%s is %s)", message, role, describeType(value));
    } else {
        runtimeError(vm, "type", "%s (got %s)", message, describeType(value));
    }
}

// The error of a binary operator that takes numbers. Its right operand is on
// top of the stack and the left one below it.
static void numberOperandsError(VM *vm) {
    Value left = vm->stackTop[-2];
    Value right = vm->stackTop[-1];
    if (!IS_NUMBER(left)) {
        operandError(vm, "Operands must be numbers", left, 1, "left operand");
    } else {
        operandError(vm, "Operands must be numbers", right, 0, "right operand");
    }
}

// What `+` says to a string, the likely slip of `"a" + "b"`.
static const char addStringMessage[] = "Operands must be numbers, '..' joins strings";

// The error of `+`: as numberOperandsError, but a string with a string or
// a number is told what joins them.
static void addOperandsError(VM *vm) {
    Value left = vm->stackTop[-2];
    Value right = vm->stackTop[-1];
    bool text = (IS_STRING(left) || IS_STRING(right)) && (IS_STRING(left) || IS_NUMBER(left)) && (IS_STRING(right) || IS_NUMBER(right));
    if (!text) {
        numberOperandsError(vm);
    } else if (!IS_NUMBER(left)) {
        operandError(vm, addStringMessage, left, 1, "left operand");
    } else {
        operandError(vm, addStringMessage, right, 0, "right operand");
    }
}

// The error of an ordering comparison: it takes two numbers or two strings.
static void comparisonError(VM *vm) {
    static const char message[] = "Operands must be two numbers or two strings";
    Value left = vm->stackTop[-2];
    Value right = vm->stackTop[-1];
    // A number and a string: the string is named, whichever side it is
    // on, as OP_LESS_CONST and the like do when the number is a constant.
    if ((!IS_NUMBER(left) && !IS_STRING(left)) || (IS_STRING(left) && IS_NUMBER(right))) {
        operandError(vm, message, left, 1, "left operand");
    } else {
        operandError(vm, message, right, 0, "right operand");
    }
}

// The error of `..`: it joins strings and numbers, two lists or two maps,
// nothing else.
static void concatError(VM *vm) {
    static const char message[] = "Operands must be two strings, two lists or two maps; a number counts as a string";
    Value left = vm->stackTop[-2];
    Value right = vm->stackTop[-1];
    // A map is only joined with a map.
    bool leftMap = IS_MAP(left) && AS_MAP(left)->kind == MAP_PLAIN;
    bool rightMap = IS_MAP(right) && AS_MAP(right)->kind == MAP_PLAIN;
    if ((leftMap || rightMap) && !IS_LIST(left) && !IS_LIST(right)) {
        static const char mapMessage[] = "A map can only be joined with a map";
        if (leftMap) {
            operandError(vm, mapMessage, right, 0, "right operand");
        } else {
            operandError(vm, mapMessage, left, 1, "left operand");
        }
        return;
    }
    // A list is only joined with a list.
    if (IS_LIST(left) || IS_LIST(right)) {
        static const char listMessage[] = "A list can only be joined with a list";
        if (IS_LIST(left)) {
            operandError(vm, listMessage, right, 0, "right operand");
        } else {
            operandError(vm, listMessage, left, 1, "left operand");
        }
        return;
    }
    // A number and a string: the string is named, whichever side it is
    // on, as OP_LESS_CONST and the like do when the number is a constant.
    if ((!IS_NUMBER(left) && !IS_STRING(left)) || (IS_STRING(left) && IS_NUMBER(right))) {
        operandError(vm, message, left, 1, "left operand");
    } else {
        operandError(vm, message, right, 0, "right operand");
    }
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
                runtimeError(vm, "memory", "%s", noxOutOfMemory);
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
        runtimeError(vm, "overflow", "Resulting list too large");
        return NULL;
    }
    if (!noxCanAllocate(vm, sizeof(ObjList) + (size_t)(countA + countB) * sizeof(Value))) {
        runtimeError(vm, "memory", "%s", noxOutOfMemory);
        return NULL;
    }
    ObjList *result = noxNewList(vm);
    noxPush(vm, OBJ_VAL(result));  // Growing the list may collect.
    if (!noxValueArrayRoom(vm, &result->items, countA + countB)) {
        noxPop(vm);
        runtimeError(vm, "memory", "%s", noxOutOfMemory);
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
static void runHook(VM *vm, int event);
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
        runtimeError(vm, "fiber", "Cannot resume a finished fiber");
        return false;
    }
    if (fiber->status == FIBER_RUNNING) {
        runtimeError(vm, "fiber", "Cannot resume a running fiber");
        return false;
    }
    if (argCount > 1) {
        runtimeError(vm, "arity", "Expect at most 1 argument to resume a fiber but got %d", argCount);
        return false;
    }
    if (vm->nativeDepth >= NOX_MAX_NATIVE_DEPTH) {
        runtimeError(vm, "overflow", "Too many nested native calls");
        return false;
    }

    Value argument = argCount == 1 ? vm->stackTop[-1] : NIL_VAL;
    vm->stackTop -= argCount + 1;  // The fiber stays reachable as the callee's value is still in it.

    ExecState *callerState = vm->fiber != NULL ? &vm->fiber->state : &vm->mainState;
    saveState(vm, callerState);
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
        *vm->stackTop++ = OBJ_VAL(closure);
        // (Resumed with nothing, a parameter takes its default value.)
        int arity = closure->function->arity;
        if (arity == 1 && argCount == 0 && closure->function->defaults == 1) {
            arity = 0;
        }
        if (arity == 1) {
            *vm->stackTop++ = argument;
        }
        started = callValue(vm, OBJ_VAL(closure), arity);
    } else {
        *vm->stackTop++ = argument;  // The value of the yield expression.
    }

    NoxResult result = started ? run(vm, 0) : NOX_RUNTIME_ERROR;
    Value value = NIL_VAL;
    if (result == RUN_YIELD) {
        value = *--vm->stackTop;
        fiber->status = FIBER_SUSPENDED;
    } else if (result == NOX_OK) {
        value = *--vm->stackTop;
        fiber->status = FIBER_DONE;
    } else {
        // Failed: close what it captured, so its stack can be dropped.
        closeUpvalues(vm, vm->stack);
        vm->frameCount = 0;
        vm->stackTop = vm->stack;
        vm->handlerCount = 0;
        fiber->status = FIBER_DONE;
    }

    vm->nativeDepth--;
    vm->fiberDepth = savedFiberDepth;
    saveState(vm, &fiber->state);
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
    *vm->stackTop++ = value;
    return true;
}

// Pushes [count] arguments a call left out, for the function to give
// their default values to (OP_JUMP_IF_GIVEN).
static bool leaveOut(VM *vm, int count) {
    if (!noxEnsureStack(vm, count)) {
        return false;
    }
    while (count-- > 0) {
        *vm->stackTop++ = UNDEFINED_VAL;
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
            runtimeError(vm, "arity", "Expect %d argument%s to make %s but got %d", expected, expected == 1 ? "" : "s", klass->name->chars, argCount);
        } else {
            runtimeError(vm, "arity", "Expect %d to %d arguments to make %s but got %d", least, expected, klass->name->chars, argCount);
        }
        return false;
    }
    if (argCount < expected && !leaveOut(vm, expected - argCount)) {
        return false;
    }
    argCount = expected;

    // The class stays reachable through the object.
    ObjMap *object = noxNewObject(vm, klass);
    vm->stackTop[-argCount - 1] = OBJ_VAL(object);

    if (klass->init != NULL) {
        // The object is also the first argument of init.
        if (vm->stackTop - vm->stack >= vm->stackCapacity && !noxEnsureStack(vm, 1)) {
            return false;
        }
        Value *first = vm->stackTop - argCount;
        memmove(first + 1, first, sizeof(Value) * (size_t)argCount);
        *first = OBJ_VAL(object);
        vm->stackTop++;
        // The arity was checked above; with a free frame and room on the
        // stack, the usual case, the frame is set up right here.
        ObjClosure *init = klass->init;
        if (vm->frameCount < vm->frameCapacity &&
            (vm->stackTop - vm->stack) + init->function->maxSlots + NOX_FRAME_SLACK <= vm->stackCapacity) {
            CallFrame *frame = &vm->frames[vm->frameCount++];
            frame->closure = init;
            frame->ip = init->function->chunk.code.values;
            frame->slots = vm->stackTop - argCount - 2;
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
        *vm->stackTop++ = klass->initializers.values[i];
        *vm->stackTop++ = OBJ_VAL(object);
        if (!callValue(vm, klass->initializers.values[i], 1)) {
            return false;
        }
    }
    return true;
}

// The name a module was registered under. Only for error messages: it
// looks through every module.
static const char *moduleName(VM *vm, ObjMap *map) {
    for (int i = 0; i < vm->modules.capacity; i++) {
        Field *field = &vm->modules.fields[i];
        if (field->key != NULL && IS_MAP(field->value) && AS_MAP(field->value) == map) {
            return field->key->chars;
        }
    }
    return "?";
}

// The error of reading or calling something an object, a class or a module
// does not have.
static void memberError(VM *vm, ObjMap *map, Value key, const char *what) {
    if (map->kind == MAP_MODULE) {
        const char *module = moduleName(vm, map);
        if (IS_STRING(key)) {
            runtimeError(vm, "name", "Module '%s' has no '%s'", module, AS_STRING(key)->chars);
        } else {
            runtimeError(vm, "name", "Module '%s' has no such key", module);
        }
        return;
    }
    const char *name = noxClassOf(map)->name->chars;
    if (map->kind == MAP_CLASS) {
        what = "function";
    }
    if (IS_STRING(key)) {
        runtimeError(vm, "name", "%s has no %s '%s'", name, what, AS_STRING(key)->chars);
    } else {
        runtimeError(vm, "name", "%s has no such %s", name, what);
    }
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

static UserdataType *findUserdataType(VM *vm, const char *tag);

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
        UserdataType *type = findUserdataType(vm, AS_USERDATA(value)->tag);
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
    Value receiver = constant != NULL || swapped ? vm->stackTop[-1] : vm->stackTop[-argCount];
    const char *typeName = NULL;
    ObjMap *home = operatorHome(vm, receiver, &typeName);
    if (home == NULL && op <= OPERATOR_DIVIDE && constant == NULL && IS_NUMBER(receiver)) {
        home = operatorHome(vm, vm->stackTop[-1], &typeName);
    }
    if (home == NULL) {
        return 0;
    }

    // An equality function is only asked about another value of its kind:
    // an object about an object, a userdata about one of its own tag.
    if (op == OPERATOR_EQUAL) {
        Value other = vm->stackTop[-1];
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
            runtimeError(vm, "type", "%s has no operator '-' of one operand", typeName);
        } else {
            runtimeError(vm, "type", "%s has no operator '%s'", typeName, operatorNames[op]);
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
        *vm->stackTop++ = *constant;
    } else if (swapped) {
        Value right = vm->stackTop[-1];
        vm->stackTop[-1] = vm->stackTop[-2];
        vm->stackTop[-2] = right;
    }
    Value *first = vm->stackTop - argCount;
    memmove(first + 1, first, sizeof(Value) * (size_t)argCount);
    *first = function;
    vm->stackTop++;
    return 1;
}

// Like callOperator below, but the function has returned when this does, so
// its result can be looked at. Asked from the running loop, the call nests
// like a native one.
static int runOperator(VM *vm, Operator op, int argCount) {
    if (vm->nativeDepth >= NOX_MAX_NATIVE_DEPTH) {
        runtimeError(vm, "overflow", "Too many nested native calls");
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
    *vm->stackTop++ = a;
    *vm->stackTop++ = b;
    int found = runOperator(vm, op, 2);
    if (found < 0) {
        return -1;
    }
    if (found == 0) {
        vm->stackTop -= 2;
        return -2;
    }
    return noxValueFalsey(*--vm->stackTop) ? 0 : 1;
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
    Value left = constant != NULL ? vm->stackTop[-1] : swapped ? vm->stackTop[-1] : vm->stackTop[-2];
    Value right = constant != NULL ? *constant : swapped ? vm->stackTop[-2] : vm->stackTop[-1];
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
        vm->stackTop--;
    }
    vm->stackTop[-1] = BOOL_VAL(answer == 1);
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
    if (found > 0 && !callValue(vm, vm->stackTop[-argCount - 1], argCount)) {
        return -1;
    }
    return found;
}

// The error of reaching for a private member from outside the classes.
static void privateError(VM *vm, ObjMap *map, Value key) {
    runtimeError(vm, "name", "'%s' is private to %s", AS_STRING(key)->chars, noxClassOf(map)->name->chars);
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
                    runtimeError(vm, "arity", "Expect %d to %d arguments to '%s' but got %d", function->arity - function->defaults, function->arity,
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
                        runtimeError(vm, "arity", "Expect %d argument%s but got %d%s", function->arity, function->arity == 1 ? "" : "s", argCount, hint);
                    } else {
                        runtimeError(vm, "arity", "Expect %d argument%s to '%s' but got %d%s", function->arity, function->arity == 1 ? "" : "s", function->identifier->chars, argCount, hint);
                    }
                    return false;
                }

                if (vm->frameCount == NOX_FRAMES_MAX) {
                    runtimeError(vm, "overflow", "Too many nested calls");
                    return false;
                }

                if (vm->frameCount == vm->frameCapacity) {
                    int capacity = vm->frameCapacity * 2;
                    if (!stackRoom(vm, sizeof(CallFrame) * (size_t)capacity)) {
                        return false;
                    }
                    vm->frames = (CallFrame *)growStack(vm, vm->frames, sizeof(CallFrame) * vm->frameCapacity, sizeof(CallFrame) * capacity);
                    vm->frameCapacity = capacity;
                }

                // The callee and its arguments are already on the stack.
                if (!noxEnsureStack(vm, closure->function->maxSlots - (argCount + 1) + NOX_FRAME_SLACK)) {
                    return false;
                }

                CallFrame *frame = &vm->frames[vm->frameCount++];
                frame->closure = closure;
                frame->ip = closure->function->chunk.code.values;

                frame->slots = vm->stackTop - argCount - 1;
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

    runtimeError(vm, "type", "Can only call functions and fibers (got %s)", describeType(callee));
    return false;
}

static ObjUpvalue *captureUpvalue(VM *vm, Value *local) {
    // The link to change: the head of the list or the next of an upvalue.
    ObjUpvalue **link = &vm->upvalues;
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
    while (vm->upvalues != NULL && vm->upvalues->location >= last) {
        ObjUpvalue *upvalue = vm->upvalues;
        upvalue->closed = *upvalue->location;
        noxBarrier(vm, upvalue->closed);
        upvalue->location = &upvalue->closed;
        upvalue->fiber = NULL;
        vm->upvalues = upvalue->next;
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

    vm->apiStart = 0;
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
    vm->handlers = NULL;
    vm->handlerCount = 0;
    vm->handlerCapacity = 0;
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

    vm->stack = NULL;
    vm->stackCapacity = 0;
    vm->frames = NULL;
    vm->frameCapacity = 0;
    vm->hook = NULL;
    vm->hookMask = 0;
    vm->inHook = false;
    vm->debugMarks = false;
    resetStack(vm);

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

    vm->stack = (Value *)growStack(vm, NULL, 0, sizeof(Value) * NOX_STACK_INITIAL);
    vm->stackCapacity = NOX_STACK_INITIAL;
    vm->frames = (CallFrame *)growStack(vm, NULL, 0, sizeof(CallFrame) * NOX_FRAMES_INITIAL);
    vm->frameCapacity = NOX_FRAMES_INITIAL;
    resetStack(vm);
}

void noxPush(VM *vm, Value value) {
    if (noxEnsureStack(vm, 1)) {
        *vm->stackTop++ = value;
    }
}

Value noxPop(VM *vm) {
    return *(--vm->stackTop);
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

    noxRawReallocate(vm, vm->stack, 0);
    noxRawReallocate(vm, vm->frames, 0);
    noxRawReallocate(vm, vm->handlers, 0);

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
/* Indexing */

// Turns an index into a position in [0, count), or [0, count] when allowEnd is
// set (assigning one past the end of a list appends). Negative indexes count
// from the end.
static const char *toPosition(VM *vm, Value key, int count, bool allowEnd, int kind, int *position) {
    // [kind]: 0 for a list, 1 for a string, 2 for a range.
    static const char *const notInteger[] = {"List index must be an integer", "String index must be an integer", "Range index must be an integer"};
    static const char *const names[] = {"List", "String", "Range"};

    if (!IS_NUMBER(key)) {
        return notInteger[kind];
    }

    Number number = AS_NUMBER(key);
    if (number != floor(number)) {
        return notInteger[kind];
    }
    Number given = number;
    if (number < 0) {
        number += count;
    }
    if (number < 0 || number > count || (number == count && !allowEnd)) {
        // The message names the index and the length; it is read before
        // anything else can write here.
        char index[32];
        noxFormatDouble(index, sizeof(index), 'g', 14, given);
        snprintf(vm->indexMessage, sizeof(vm->indexMessage), "%s index %s out of bounds (length %d)", names[kind], index, count);
        return vm->indexMessage;
    }

    *position = (int)number;
    return NULL;
}

// The entry of [key] in a map small enough to have no index, found by
// comparing bits alone, or NULL if that fails (the general lookup then
// decides). Bits match only for equal keys; a nil key can match nothing
// but a deleted entry, whose value is nil as well.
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

// What the host said about the userdata type [tag]; NULL if nothing.
static UserdataType *findUserdataType(VM *vm, const char *tag) {
    if (tag == NULL) {
        return NULL;
    }
    // Usually the very same string literal names the type everywhere.
    for (int i = 0; i < vm->userdataTypeCount; i++) {
        if (vm->userdataTypes[i].tag == tag) {
            return &vm->userdataTypes[i];
        }
    }
    for (int i = 0; i < vm->userdataTypeCount; i++) {
        if (strcmp(vm->userdataTypes[i].tag, tag) == 0) {
            return &vm->userdataTypes[i];
        }
    }
    return NULL;
}

ObjMap *noxUserdataFields(VM *vm, const char *tag) {
    UserdataType *type = findUserdataType(vm, tag);
    return type == NULL ? NULL : type->fields;
}

// The same, adding an empty entry for a new type.
static UserdataType *userdataType(VM *vm, const char *tag) {
    UserdataType *type = findUserdataType(vm, tag);
    if (type != NULL) {
        return type;
    }

    if (vm->userdataTypeCount == vm->userdataTypeCapacity) {
        int capacity = GROW_CAPACITY(vm->userdataTypeCapacity);
        vm->userdataTypes = GROW_ARRAY(vm, UserdataType, vm->userdataTypes, vm->userdataTypeCapacity, capacity);
        vm->userdataTypeCapacity = capacity;
    }
    type = &vm->userdataTypes[vm->userdataTypeCount++];
    type->tag = tag;
    type->fields = NULL;
    type->get = NULL;
    type->set = NULL;
    return type;
}

// [fields] must be reachable (on the stack, say): adding the type allocates.
void noxSetUserdataFields(VM *vm, const char *tag, ObjMap *fields) {
    userdataType(vm, tag)->fields = fields;
}

// A native function for a type's get or set, named for error messages.
static ObjNative *accessor(VM *vm, NoxCFunction function, const char *name) {
    ObjString *identifier = noxCopyString(vm, name, (int)strlen(name));
    noxPush(vm, OBJ_VAL(identifier));  // Making the function may collect.
    ObjNative *native = noxNewNative(vm, function, identifier, 0);
    noxPop(vm);
    return native;
}

void noxSetUserdataAccess(VM *vm, const char *tag, NoxCFunction get, NoxCFunction set) {
    // Each function is stored as soon as it exists: the types are roots,
    // and making the next one may collect. The array may move as well.
    userdataType(vm, tag)->get = NULL;
    userdataType(vm, tag)->set = NULL;
    if (get != NULL) {
        ObjNative *native = accessor(vm, get, "get");
        userdataType(vm, tag)->get = native;
    }
    if (set != NULL) {
        ObjNative *native = accessor(vm, set, "set");
        userdataType(vm, tag)->set = native;
    }
}

// Reading a field of a userdata: the userdata and the key are the top two
// values of the stack and are replaced by the result. The fields of the
// type come first; what they do not have is asked of the type's get
// function. False if that raised an error. [depth] is how many instructions
// after the one that made the userdata the failing one is, for the message.
static bool userdataGet(VM *vm, int depth) {
    Value object = vm->stackTop[-2];
    Value key = vm->stackTop[-1];
    UserdataType *type = findUserdataType(vm, AS_USERDATA(object)->tag);
    if (type == NULL || (type->fields == NULL && type->get == NULL)) {
        operandError(vm, "This userdata has no fields", object, depth, NULL);
        return false;
    }

    Value result = NIL_VAL;
    if (type->fields != NULL && noxMapLookup(type->fields, key, &result)) {
        vm->stackTop -= 1;
        vm->stackTop[-1] = result;
        return true;
    }
    if (type->get == NULL) {
        vm->stackTop -= 1;
        vm->stackTop[-1] = NIL_VAL;
        return true;
    }

    // get(userdata, key): slide the two up to make room for the function.
    ObjNative *get = type->get;
    if (!noxEnsureStack(vm, 1)) {
        return false;
    }
    vm->stackTop[0] = vm->stackTop[-1];
    vm->stackTop[-1] = vm->stackTop[-2];
    vm->stackTop[-2] = OBJ_VAL(get);
    vm->stackTop++;
    return callNative(vm, get, 2);  // Leaves its result in their place.
}

// Assigning to a field of a userdata: the userdata, the key and the value
// are the top three values of the stack and are replaced by the value, as
// by any assignment. It is up to the type's set function; without one the
// fields cannot be assigned. False if an error was raised.
static bool userdataSet(VM *vm, int depth) {
    Value object = vm->stackTop[-3];
    UserdataType *type = findUserdataType(vm, AS_USERDATA(object)->tag);
    if (type == NULL || type->set == NULL) {
        operandError(vm, "The fields of this userdata cannot be assigned", object, depth, NULL);
        return false;
    }

    // value, then set(userdata, key, value): the copy underneath keeps the
    // value alive to be the result.
    ObjNative *set = type->set;
    if (!noxEnsureStack(vm, 2)) {
        return false;
    }
    Value key = vm->stackTop[-2];
    Value value = vm->stackTop[-1];
    vm->stackTop[-3] = value;
    vm->stackTop[-2] = OBJ_VAL(set);
    vm->stackTop[-1] = object;
    vm->stackTop[0] = key;
    vm->stackTop[1] = value;
    vm->stackTop += 2;
    if (!callNative(vm, set, 3)) {
        return false;
    }
    vm->stackTop--;  // What set returned; the value is left.
    return true;
}

const char *noxGetIndex(VM *vm, Value object, Value key, Value *result) {
    if (IS_LIST(object)) {
        ObjList *list = AS_LIST(object);
        int position;
        const char *error = toPosition(vm, key, list->items.count, false, 0, &position);
        if (error != NULL) {
            return error;
        }
        *result = list->items.values[position];
        return NULL;
    }

    if (IS_MAP(object)) {
        if (!noxMapLookup(AS_MAP(object), key, result)) {
            if (AS_MAP(object)->kind != MAP_PLAIN) {
                return "No such field";
            }
            *result = NIL_VAL;
        }
        return NULL;
    }

    if (IS_STRING(object)) {
        ObjString *string = AS_STRING(object);
        int position;
        const char *error = toPosition(vm, key, string->length, false, 1, &position);
        if (error != NULL) {
            return error;
        }
        *result = OBJ_VAL(noxCopyString(vm, string->chars + position, 1));
        return NULL;
    }

    if (IS_RANGE(object)) {
        // The number a loop over the range would give at that step.
        ObjRange *range = AS_RANGE(object);
        int position;
        const char *error = toPosition(vm, key, noxRangeCount(range), false, 2, &position);
        if (error != NULL) {
            return error;
        }
        *result = NUMBER_VAL(range->start + position * range->step);
        return NULL;
    }

    if (IS_ERROR(object)) {
        *result = IS_STRING(key) ? errorField(vm, AS_ERROR(object), AS_STRING(key)) : NIL_VAL;
        return NULL;
    }

    if (IS_USERDATA(object)) {
        // Only the fields its type shares: this is how the host's C code
        // reads them. A script's read may call the type's get function and
        // is handled by the interpreter (userdataGet).
        UserdataType *type = findUserdataType(vm, AS_USERDATA(object)->tag);
        if (type == NULL || type->fields == NULL) {
            return "This userdata has no fields";
        }
        if (!noxMapLookup(type->fields, key, result)) {
            *result = NIL_VAL;
        }
        return NULL;
    }

    return "Only lists, maps, strings, ranges and errors can be indexed";
}

// Resolves the bound of a slice: nil is [fallback], negative counts from
// the end, and anything outside is clamped to [0, count].
static bool sliceBound(Value bound, int count, int fallback, int *position) {
    if (IS_NIL(bound)) {
        *position = fallback;
        return true;
    }
    if (!IS_NUMBER(bound) || AS_NUMBER(bound) != floor(AS_NUMBER(bound))) {
        return false;
    }
    Number number = AS_NUMBER(bound);
    if (number < 0) {
        number += count;
    }
    *position = number < 0 ? 0 : number > count ? count : (int)number;
    return true;
}

const char noxOutOfMemory[] = "Out of memory";

const char *noxSlice(VM *vm, Value object, Value start, Value end, Value *result) {
    if (!IS_LIST(object) && !IS_STRING(object) && !IS_RANGE(object)) {
        return "Only lists, strings and ranges can be sliced";
    }

    int count = IS_LIST(object) ? AS_LIST(object)->items.count : IS_STRING(object) ? AS_STRING(object)->length : noxRangeCount(AS_RANGE(object));
    int from, to;
    if (!sliceBound(start, count, 0, &from) || !sliceBound(end, count, count, &to)) {
        return "Slice bounds must be integers";
    }
    int length = to > from ? to - from : 0;

    if (IS_STRING(object)) {
        if (!noxCanAllocate(vm, (size_t)length + 1)) {
            return noxOutOfMemory;
        }
        *result = OBJ_VAL(noxNewString(vm, AS_STRING(object)->chars + from, length));
        return NULL;
    }

    if (IS_RANGE(object)) {
        // A part of a range is a range: the same steps, fewer of them.
        ObjRange *range = AS_RANGE(object);
        if (!noxCanAllocate(vm, sizeof(ObjRange))) {
            return noxOutOfMemory;
        }
        double first = range->start + from * range->step;
        ObjRange *part = noxNewRange(vm, first, range->start + to * range->step, range->step);
        if (noxRangeCount(part) != length) {
            // A step that is not a whole number may round the end past
            // one step more or less: end halfway into the last step.
            part->end = length == 0 ? first : first + (length - 0.5) * range->step;
        }
        *result = OBJ_VAL(part);
        return NULL;
    }

    ObjList *slice = noxNewList(vm);
    noxPush(vm, OBJ_VAL(slice));  // Growing the list may collect.
    if (!noxValueArrayRoom(vm, &slice->items, length)) {
        noxPop(vm);
        return noxOutOfMemory;
    }
    for (int i = 0; i < length; i++) {
        noxWriteValueArray(vm, &slice->items, AS_LIST(object)->items.values[from + i]);
    }
    noxPop(vm);
    *result = OBJ_VAL(slice);
    return NULL;
}

const char *noxSetIndex(VM *vm, Value object, Value key, Value value) {
    if (IS_LIST(object)) {
        ObjList *list = AS_LIST(object);
        int position;
        const char *error = toPosition(vm, key, list->items.count, true, 0, &position);
        if (error != NULL) {
            return error;
        }
        if (position == list->items.count) {
            if (!noxValueArrayRoom(vm, &list->items, 1)) {
                return noxOutOfMemory;
            }
            noxWriteValueArray(vm, &list->items, value);
        } else {
            noxBarrier(vm, value);
            list->items.values[position] = value;
        }
        return NULL;
    }

    if (IS_MAP(object)) {
        if (IS_NIL(key)) {
            return "Map key cannot be nil";
        }
        if (!noxIsValidMapKey(key)) {
            return "Map key cannot be NaN";
        }
        ObjMap *map = AS_MAP(object);
        if (map->kind == MAP_CLASS) {
            return "A class cannot be changed";
        }
        if (map->kind == MAP_MODULE) {
            return "A module cannot be changed";
        }
        if (map->kind == MAP_OBJECT) {
            // An object has the fields of its class, no more and no fewer.
            return noxMapReplace(vm, map, key, value) ? NULL : "No such field";
        }
        if (map->entryCount == map->entryCapacity && !noxMapRoom(vm, map)) {
            return noxOutOfMemory;
        }
        noxMapSet(vm, map, key, value);
        return NULL;
    }

    return "Only lists and maps support index assignment";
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

// Reports [event] to the hook of nox_set_hook, with the line the innermost
// function is at: its ip has just been noted.
// Runs [look] on an empty stack window above everything the script has,
// as a hook: it may look around with the API but runs no script.
static void withWindow(VM *vm, void (*look)(VM *vm, void *data), void *data) {
    int top = (int)(vm->stackTop - vm->stack);
    int savedApiStart = vm->apiStart;
    vm->apiStart = top;
    vm->inHook = true;
    look(vm, data);
    vm->inHook = false;
    vm->stackTop = vm->stack + top;
    vm->apiStart = savedApiStart;
}

typedef struct {
    int event;
    int line;
} HookCall;

static void callHook(VM *vm, void *data) {
    HookCall *call = (HookCall *)data;
    vm->hook(vm, call->event, call->line);
}

static void runHook(VM *vm, int event) {
    if (vm->inHook) {
        return;
    }
    CallFrame *frame = &vm->frames[vm->frameCount - 1];
    Chunk *chunk = &frame->closure->function->chunk;
    HookCall call = {event, noxChunkLine(chunk, (int)(frame->ip - chunk->code.values) - 1)};
    withWindow(vm, callHook, &call);
}

static NoxResult runLoop(VM *vm, int baseFrame) {
// In a test build every push checks that there is room (the compiler's
// maxSlots and the VM's growing of the stack promise it) and every pop and
// peek that it stays within the running frame.
#define PUSH(value)     (NOX_ASSERT(vm->stackTop < vm->stack + vm->stackCapacity), *vm->stackTop++ = value)
#define POP()           (NOX_ASSERT(vm->stackTop > slots), *(--vm->stackTop))
#define DROP()          (NOX_ASSERT(vm->stackTop > slots), vm->stackTop--)
#define PEEK1()         (NOX_ASSERT(vm->stackTop - 1 >= slots), *(vm->stackTop - 1))
#define PEEK2()         (NOX_ASSERT(vm->stackTop - 2 >= slots), *(vm->stackTop - 2))
#define PEEKN(n)        (NOX_ASSERT(vm->stackTop - 1 - (n) >= slots), *(vm->stackTop - 1 - (n)))
#define READ_BYTE()     (*ip++)
#define READ_SHORT()    (ip += 2, (uint16_t)((ip[-2] << 8) | ip[-1]))
#define READ_CONSTANT() (frame->closure->function->chunk.constants.values[READ_SHORT()])
#define READ_STRING()   AS_STRING(READ_CONSTANT())

#if NOX_COMPUTED_GOTO
    // Each instruction jumps straight to the next one's code, which lets the
    // CPU predict every jump separately (GCC and Clang extension).
    static void *dispatchTable[] = {
#define X(name, effect) &&op_##name,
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
        frame = &vm->frames[vm->frameCount - 1];    \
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
                closeUpvalues(vm, vm->stackTop - 1);
                DROP();
                DISPATCH();
            }
            CASE(OP_GET_GLOBAL) {
                uint16_t slot = READ_SHORT();
                Value value = vm->globalValues.values[slot];
                if (IS_UNDEFINED(value)) {
                    SYNC_IP(), runtimeError(vm, "name", "Undefined variable '%s'", AS_STRING(vm->globalNames.values[slot])->chars);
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
                    SYNC_IP(), runtimeError(vm, "name", "Undefined variable '%s'", AS_STRING(vm->globalNames.values[slot])->chars);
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
                vm->stackTop[-1] = BOOL_VAL(equal);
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
                        vm->stackTop[-1] = BOOL_VAL(noxValueFalsey(PEEK1()));
                        DISPATCH();
                    }
                }
                DROP();
                vm->stackTop[-1] = BOOL_VAL(!equal);
                DISPATCH();
            }
            CASE(OP_GREATER) {
                if (!IS_NUMBER(PEEK1()) || !IS_NUMBER(PEEK2())) {
                    if (IS_STRING(PEEK1()) && IS_STRING(PEEK2())) {
                        int order = noxCompareStrings(AS_STRING(PEEK2()), AS_STRING(PEEK1()));
                        DROP();
                        vm->stackTop[-1] = BOOL_VAL(order > 0);
                        DISPATCH();
                    }
                    OPERATOR(OPERATOR_LESS, 2, NULL, true);
                    SYNC_IP(), comparisonError(vm);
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
                        vm->stackTop[-1] = BOOL_VAL(order >= 0);
                        DISPATCH();
                    }
                    OPERATOR(OPERATOR_LESS_EQUAL, 2, NULL, true);
                    SYNC_IP(), comparisonError(vm);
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
                        vm->stackTop[-1] = BOOL_VAL(order < 0);
                        DISPATCH();
                    }
                    OPERATOR(OPERATOR_LESS, 2, NULL, false);
                    SYNC_IP(), comparisonError(vm);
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
                        vm->stackTop[-1] = BOOL_VAL(order <= 0);
                        DISPATCH();
                    }
                    OPERATOR(OPERATOR_LESS_EQUAL, 2, NULL, false);
                    SYNC_IP(), comparisonError(vm);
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
                    SYNC_IP(), addOperandsError(vm);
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
                    SYNC_IP(), numberOperandsError(vm);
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
                    SYNC_IP(), numberOperandsError(vm);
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
                    SYNC_IP(), numberOperandsError(vm);
                    goto handleError;
                }
                Number b = AS_NUMBER(POP());
                Number a = AS_NUMBER(POP());
                PUSH(NUMBER_VAL(a / b));
                DISPATCH();
            }
            CASE(OP_MODULO) {
                if (!IS_NUMBER(PEEK1()) || !IS_NUMBER(PEEK2())) {
                    SYNC_IP(), numberOperandsError(vm);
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
                    SYNC_IP(), numberOperandsError(vm);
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
                    SYNC_IP(), numberOperandsError(vm);
                    goto handleError;
                }
                Number b = AS_NUMBER(POP());
                Number a = AS_NUMBER(POP());
                PUSH(NUMBER_VAL(noxPow(a, b)));
                DISPATCH();
            }
            CASE(OP_BIT_AND) {
                if (!IS_NUMBER(PEEK1()) || !IS_NUMBER(PEEK2())) {
                    SYNC_IP(), numberOperandsError(vm);
                    goto handleError;
                }
                Number b = AS_NUMBER(POP());
                Number a = AS_NUMBER(POP());
                PUSH(NUMBER_VAL((Number)(toUint32(a) & toUint32(b))));
                DISPATCH();
            }
            CASE(OP_BIT_OR) {
                if (!IS_NUMBER(PEEK1()) || !IS_NUMBER(PEEK2())) {
                    SYNC_IP(), numberOperandsError(vm);
                    goto handleError;
                }
                Number b = AS_NUMBER(POP());
                Number a = AS_NUMBER(POP());
                PUSH(NUMBER_VAL((Number)(toUint32(a) | toUint32(b))));
                DISPATCH();
            }
            CASE(OP_BIT_XOR) {
                if (!IS_NUMBER(PEEK1()) || !IS_NUMBER(PEEK2())) {
                    SYNC_IP(), numberOperandsError(vm);
                    goto handleError;
                }
                Number b = AS_NUMBER(POP());
                Number a = AS_NUMBER(POP());
                PUSH(NUMBER_VAL((Number)(toUint32(a) ^ toUint32(b))));
                DISPATCH();
            }
            CASE(OP_SHIFT_LEFT) {
                if (!IS_NUMBER(PEEK1()) || !IS_NUMBER(PEEK2())) {
                    SYNC_IP(), numberOperandsError(vm);
                    goto handleError;
                }
                Number b = AS_NUMBER(POP());
                Number a = AS_NUMBER(POP());
                PUSH(NUMBER_VAL((Number)(shiftBits(toUint32(a), b))));
                DISPATCH();
            }
            CASE(OP_SHIFT_RIGHT) {
                if (!IS_NUMBER(PEEK1()) || !IS_NUMBER(PEEK2())) {
                    SYNC_IP(), numberOperandsError(vm);
                    goto handleError;
                }
                Number b = AS_NUMBER(POP());
                Number a = AS_NUMBER(POP());
                PUSH(NUMBER_VAL((Number)(shiftBits(toUint32(a), -b))));
                DISPATCH();
            }
            CASE(OP_BIT_NOT) {
                if (!IS_NUMBER(PEEK1())) {
                    SYNC_IP(), operandError(vm, "Operand must be a number", PEEK1(), 0, NULL);
                    goto handleError;
                }
                vm->stackTop[-1] = NUMBER_VAL((Number)(uint32_t)~toUint32(AS_NUMBER(PEEK1())));
                DISPATCH();
            }
            CASE(OP_NOT) {
                vm->stackTop[-1] = BOOL_VAL(noxValueFalsey(PEEK1()));
                DISPATCH();
            }
            CASE(OP_NEGATE) {
                if (!IS_NUMBER(PEEK1())) {
                    OPERATOR(OPERATOR_NEGATE, 1, NULL, false);
                    SYNC_IP(), operandError(vm, "Operand must be a number", PEEK1(), 0, NULL);
                    goto handleError;
                }
                vm->stackTop[-1] = NUMBER_VAL(-AS_NUMBER(PEEK1()));
                DISPATCH();
            }
            CASE(OP_CONCAT) {
                ObjString *small = noxConcatShort(vm, PEEK2(), PEEK1());
                if (small != NULL) {
                    DROP();
                    vm->stackTop[-1] = OBJ_VAL(small);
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
                    vm->stackTop[-1] = OBJ_VAL(merged);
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
                    vm->stackTop[-1] = OBJ_VAL(joined);
                    DISPATCH();
                }

                // Only text and numbers are joined; anything else goes
                // through str() or an interpolation first.
                if ((!IS_STRING(PEEK1()) && !IS_NUMBER(PEEK1())) || (!IS_STRING(PEEK2()) && !IS_NUMBER(PEEK2()))) {
                    SYNC_IP(), concatError(vm);
                    goto handleError;
                }

                // Replace the operands with their string forms in place, so
                // the new strings stay reachable while the result is built.
                ObjString *right = noxStringifyValue(vm, PEEK1());
                if (right != NULL) {
                    vm->stackTop[-1] = OBJ_VAL(right);
                }
                ObjString *left = right != NULL ? noxStringifyValue(vm, PEEK2()) : NULL;
                if (left == NULL) {
                    SYNC_IP(), runtimeError(vm, "memory", "%s", noxOutOfMemory);
                    goto handleError;
                }
                vm->stackTop[-2] = OBJ_VAL(left);
                if ((int64_t)AS_STRING(PEEK2())->length + AS_STRING(PEEK1())->length > NOX_MAX_STRING) {
                    SYNC_IP(), runtimeError(vm, "overflow", "Resulting string too large");
                    goto handleError;
                }
                if (!noxCanAllocate(vm, noxConcatSize(AS_STRING(PEEK2()), AS_STRING(PEEK1())))) {
                    SYNC_IP(), runtimeError(vm, "memory", "%s", noxOutOfMemory);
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
                        SYNC_IP(), runtimeError(vm, "memory", "%s", noxOutOfMemory);
                        goto handleError;
                    }
                    vm->stackTop[-1] = OBJ_VAL(text);
                }
                DISPATCH();
            }
            CASE(OP_FORMAT) {
                // An interpolated value with a format: "%(value:8.2)".
                int flags = READ_BYTE();
                int width = READ_BYTE();
                int precision = READ_BYTE();
                if ((flags & (NOX_FORMAT_PRECISION | NOX_FORMAT_ZERO)) && !IS_NUMBER(PEEK1())) {
                    SYNC_IP(), operandError(vm, (flags & NOX_FORMAT_PRECISION) ? "Only a number can be given decimals" : "Only a number can be padded with zeros", PEEK1(), 0, NULL);
                    goto handleError;
                }
                ObjString *text = noxFormatValue(vm, PEEK1(), flags, width, precision);
                if (text == NULL) {
                    SYNC_IP(), runtimeError(vm, "memory", "%s", noxOutOfMemory);
                    goto handleError;
                }
                vm->stackTop[-1] = OBJ_VAL(text);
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
                    SYNC_IP(), operandError(vm, "Operand must be a string, list, map or range", a, 0, NULL);
                    goto handleError;
                }
                vm->stackTop[-1] = NUMBER_VAL(length);
                DISPATCH();
            }
            CASE(OP_UNPACK) {
                // Replaces a list of exactly [count] values with the values.
                int count = READ_BYTE();
                Value value = PEEK1();
                if (!IS_LIST(value)) {
                    SYNC_IP(), operandError(vm, "Can only unpack a list", value, 0, NULL);
                    goto handleError;
                }
                ObjList *list = AS_LIST(value);
                if (list->items.count != count) {
                    SYNC_IP(), runtimeError(vm, "index", "Expect a list of %d values to unpack but got %d", count, list->items.count);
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
                    SYNC_IP(), runtimeError(vm, "memory", "%s", noxOutOfMemory);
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
                    SYNC_IP(), runtimeError(vm, "memory", "%s", noxOutOfMemory);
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
                    SYNC_IP(), runtimeError(vm, ERROR_KIND(error, "index"), "%s", error);
                    goto handleError;
                }
                DROP();
                DROP();
                DISPATCH();
            }
            CASE(OP_GET_GUARDED) {
                if (IS_MAP(PEEK2()) && IS_HIDDEN(AS_MAP(PEEK2()), PEEK1())) {
                    SYNC_IP(), privateError(vm, AS_MAP(PEEK2()), PEEK1());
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
                            vm->stackTop[-1] = map->entries[(int)AS_NUMBER(site[2])].value;
                            DISPATCH();
                        }
                        int position = noxMapFindPosition(map, site[0]);
                        if (position >= 0) {
                            site[1] = OBJ_VAL(map->parent);
                            site[2] = NUMBER_VAL(position);
                            noxBarrier(vm, site[1]);
                            vm->stackTop[-1] = map->entries[position].value;
                            DISPATCH();
                        }
                    } else {
                        MapEntry *entry = smallMapFind(map, site[0]);
                        if (entry != NULL) {
                            vm->stackTop[-1] = entry->value;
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
                            SYNC_IP(), memberError(vm, AS_MAP(PEEK2()), PEEK1(), "field");
                            goto handleError;
                        }
                        result = NIL_VAL;
                    }
                    DROP();
                    vm->stackTop[-1] = result;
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
                        operandError(vm, error, PEEK2(), 1 - fused, NULL);
                    } else {
                        runtimeError(vm, ERROR_KIND(error, "index"), "%s", error);
                    }
                    goto handleError;
                }
                DROP();
                vm->stackTop[-1] = result;
                DISPATCH();
            }
            CASE(OP_SLICE) {
                Value result;
                SYNC_IP();
                const char *error = noxSlice(vm, PEEKN(2), PEEK2(), PEEK1(), &result);
                if (error != NULL) {
                    if (!IS_LIST(PEEKN(2)) && !IS_STRING(PEEKN(2)) && !IS_RANGE(PEEKN(2))) {
                        operandError(vm, error, PEEKN(2), 2, NULL);
                    } else {
                        runtimeError(vm, ERROR_KIND(error, "index"), "%s", error);
                    }
                    goto handleError;
                }
                DROP();
                DROP();
                vm->stackTop[-1] = result;
                DISPATCH();
            }
            CASE(OP_SET_GUARDED) {
                if (IS_MAP(PEEKN(2)) && IS_HIDDEN(AS_MAP(PEEKN(2)), PEEK2())) {
                    SYNC_IP(), privateError(vm, AS_MAP(PEEKN(2)), PEEK2());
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
                            vm->stackTop[-2] = PEEK1();
                            DROP();
                            DISPATCH();
                        }
                    } else if (map->kind == MAP_PLAIN && !IS_NIL(PEEK1())) {
                        MapEntry *entry = smallMapFind(map, site[0]);
                        if (entry != NULL) {
                            noxBarrier(vm, PEEK1());
                            entry->value = PEEK1();
                            vm->stackTop[-2] = PEEK1();
                            DROP();
                            DISPATCH();
                        }
                    }
                }
                // Everything else as OP_SET_INDEX does it, with the key
                // between the container and the value.
                vm->stackTop[0] = vm->stackTop[-1];
                vm->stackTop[-1] = site[0];
                vm->stackTop++;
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
                        SYNC_IP(), runtimeError(vm, "type", "A class cannot be changed (%s)", noxClassOf(map)->name->chars);
                        goto handleError;
                    }
                    if (map->kind == MAP_MODULE) {
                        SYNC_IP(), runtimeError(vm, "type", "A module cannot be changed (%s)", moduleName(vm, map));
                        goto handleError;
                    }
                    MapEntry *entry = smallMapFind(map, PEEK2());
                    if (entry != NULL) {
                        noxBarrier(vm, PEEK1());
                        entry->value = PEEK1();
                    } else if (!noxMapReplace(vm, map, PEEK2(), PEEK1())) {
                        SYNC_IP(), memberError(vm, map, PEEK2(), "field");
                        goto handleError;
                    }
                    vm->stackTop[-3] = PEEK1();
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
                            SYNC_IP(), runtimeError(vm, "memory", "%s", noxOutOfMemory);
                            goto handleError;
                        }
                        noxMapSet(vm, map, PEEK2(), PEEK1());
                    }
                    vm->stackTop[-3] = PEEK1();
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
                        operandError(vm, error, PEEKN(2), 2 - fused, NULL);
                    } else {
                        runtimeError(vm, ERROR_KIND(error, "index"), "%s", error);
                    }
                    goto handleError;
                }
                // Like any assignment, this leaves the assigned value.
                vm->stackTop[-3] = PEEK1();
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
                        vm->stackTop -= names == 2 ? 2 : 1;
                        ip += offset;
                        DISPATCH();
                    }
                    *state = NUMBER_VAL(position + 1);
                } else {
                    SYNC_IP(), runtimeError(vm, "type", "Can only iterate over lists, maps, strings, fibers and ranges (got %s)", describeType(*iterable));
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

                for (int i = 0; i < vm->frameCount; i++) {
                    if (vm->frames[i].module != NULL && noxStringsEqual(vm->frames[i].module, name)) {
                        SYNC_IP(), runtimeError(vm, "import", "Cyclic import of module '%s'", name->chars);
                        goto handleError;
                    }
                }

                if (vm->config.load == NULL) {
                    SYNC_IP(), runtimeError(vm, "import", "Cannot import module '%s' without a module loader", name->chars);
                    goto handleError;
                }

                // The loader pushes the source in an API window of its own.
                int base = (int)(vm->stackTop - vm->stack);
                int savedApiStart = vm->apiStart;
                vm->apiStart = base;
                SYNC_IP();  // The loader may run code and report errors.
                bool found = vm->config.load(vm, name->chars);
                vm->apiStart = savedApiStart;

                if (vm->errorState == ERROR_PENDING) {
                    vm->stackTop = vm->stack + base;
                    if (vm->errorHasValue) {
                        vm->errorHasValue = false;
                        raiseValue(vm, vm->errorValue, vm->errorKind);
                    } else {
                        SYNC_IP(), runtimeError(vm, vm->errorKind, "%s", vm->errorMessage);
                    }
                    goto handleError;
                }

                Value source = vm->stackTop > vm->stack + base ? vm->stackTop[-1] : NIL_VAL;
                vm->stackTop = vm->stack + base;
                if (!found || !IS_STRING(source)) {
                    SYNC_IP(), runtimeError(vm, "import", "Cannot find module '%s'", name->chars);
                    goto handleError;
                }

                // Keep the source alive while compiling, then replace it with
                // the module's function and closure.
                PUSH(source);
                ObjFunction *function = noxCompileModule(vm, name->chars, noxCString(vm, AS_STRING(source)));
                if (function == NULL) {
                    DROP();
                    SYNC_IP(), runtimeError(vm, "import", "Cannot compile module '%s'", name->chars);
                    goto handleError;
                }
                vm->stackTop[-1] = OBJ_VAL(function);
                ObjClosure *closure = noxNewClosure(vm, function);
                vm->stackTop[-1] = OBJ_VAL(closure);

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
                if (vm->handlerCount == vm->handlerCapacity) {
                    if (vm->handlerCount == NOX_MAX_TRY) {
                        SYNC_IP(), runtimeError(vm, "overflow", "Too many try blocks and defers open at once");
                        goto handleError;
                    }
                    int capacity = vm->handlerCapacity < 8 ? 8 : vm->handlerCapacity * 2;
                    vm->handlers = (TryHandler *)growStack(vm, vm->handlers, sizeof(TryHandler) * vm->handlerCapacity, sizeof(TryHandler) * capacity);
                    vm->handlerCapacity = capacity;
                }
                TryHandler *handler = &vm->handlers[vm->handlerCount++];
                handler->frameCount = vm->frameCount;
                handler->stackSlot = (int)(vm->stackTop - vm->stack);
                handler->ip = ip + offset;
                DISPATCH();
            }
            CASE(OP_END_TRY) {
                // The try block that ends is this frame's latest.
                NOX_ASSERT(vm->handlerCount > 0 && vm->handlers[vm->handlerCount - 1].frameCount == vm->frameCount);
                vm->handlerCount--;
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
                    SYNC_IP(), operandError(vm, IS_STRING(PEEK1()) ? addStringMessage : "Operands must be numbers", PEEK1(), 0, "left operand");
                    goto handleError;
                }
                vm->stackTop[-1] = NUMBER_VAL(AS_NUMBER(PEEK1()) + AS_NUMBER(constant));
                DISPATCH();
            }
            CASE(OP_SUBTRACT_CONST) {
                Value constant = READ_CONSTANT();
                if (!IS_NUMBER(PEEK1())) {
                    OPERATOR(OPERATOR_SUBTRACT, 2, &constant, false);
                    SYNC_IP(), operandError(vm, "Operands must be numbers", PEEK1(), 0, "left operand");
                    goto handleError;
                }
                vm->stackTop[-1] = NUMBER_VAL(AS_NUMBER(PEEK1()) - AS_NUMBER(constant));
                DISPATCH();
            }
            CASE(OP_MULTIPLY_CONST) {
                Value constant = READ_CONSTANT();
                if (!IS_NUMBER(PEEK1())) {
                    OPERATOR(OPERATOR_MULTIPLY, 2, &constant, false);
                    SYNC_IP(), operandError(vm, "Operands must be numbers", PEEK1(), 0, "left operand");
                    goto handleError;
                }
                vm->stackTop[-1] = NUMBER_VAL(AS_NUMBER(PEEK1()) * AS_NUMBER(constant));
                DISPATCH();
            }
            CASE(OP_LESS_CONST) {
                Value constant = READ_CONSTANT();
                if (!IS_NUMBER(PEEK1())) {
                    OPERATOR(OPERATOR_LESS, 2, &constant, false);
                    SYNC_IP(), operandError(vm, "Operands must be two numbers or two strings", PEEK1(), 0, "left operand");
                    goto handleError;
                }
                vm->stackTop[-1] = BOOL_VAL(AS_NUMBER(PEEK1()) < AS_NUMBER(constant));
                DISPATCH();
            }
            CASE(OP_LESS_EQUAL_CONST) {
                Value constant = READ_CONSTANT();
                if (!IS_NUMBER(PEEK1())) {
                    OPERATOR(OPERATOR_LESS_EQUAL, 2, &constant, false);
                    SYNC_IP(), operandError(vm, "Operands must be two numbers or two strings", PEEK1(), 0, "left operand");
                    goto handleError;
                }
                vm->stackTop[-1] = BOOL_VAL(AS_NUMBER(PEEK1()) <= AS_NUMBER(constant));
                DISPATCH();
            }
            CASE(OP_GREATER_CONST) {
                Value constant = READ_CONSTANT();
                if (!IS_NUMBER(PEEK1())) {
                    SYNC_IP(), operandError(vm, "Operands must be two numbers or two strings", PEEK1(), 0, "left operand");
                    goto handleError;
                }
                vm->stackTop[-1] = BOOL_VAL(AS_NUMBER(PEEK1()) > AS_NUMBER(constant));
                DISPATCH();
            }
            CASE(OP_GREATER_EQUAL_CONST) {
                Value constant = READ_CONSTANT();
                if (!IS_NUMBER(PEEK1())) {
                    SYNC_IP(), operandError(vm, "Operands must be two numbers or two strings", PEEK1(), 0, "left operand");
                    goto handleError;
                }
                vm->stackTop[-1] = BOOL_VAL(AS_NUMBER(PEEK1()) >= AS_NUMBER(constant));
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
                    SYNC_IP(), runtimeError(vm, "name", "Undefined variable '%s'", AS_STRING(vm->globalNames.values[slot])->chars);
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
                    SYNC_IP(), privateError(vm, AS_MAP(PEEK1()), name);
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
                        memberError(vm, AS_MAP(receiver), name, "method");
                    } else if (IS_MAP(receiver) || IS_USERDATA(receiver)) {
                        runtimeError(vm, "type", "Can only call functions and fibers (method '%s' is nil)", AS_STRING(name)->chars);
                    } else if (methods != NULL) {
                        runtimeError(vm, "name", "No method '%s' on %s", AS_STRING(name)->chars, describeType(receiver));
                    } else {
                        operandError(vm, "This value has no methods", receiver, 0, NULL);
                    }
                    goto handleError;
                }
                vm->stackTop[-1] = function;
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
                    if (argCount == function->arity && vm->frameCount < vm->frameCapacity &&
                        (vm->stackTop - vm->stack) + function->maxSlots + NOX_FRAME_SLACK <= vm->stackCapacity) {
                        frame = &vm->frames[vm->frameCount++];
                        frame->closure = closure;
                        frame->ip = ip = function->chunk.code.values;
                        frame->slots = slots = vm->stackTop - argCount - 1;
                        frame->module = NULL;
                        DISPATCH();
                    }
                }

                if (!IS_OBJ(callee) || (OBJ_TYPE(callee) != OBJ_CLOSURE && OBJ_TYPE(callee) != OBJ_NATIVE &&
                                        OBJ_TYPE(callee) != OBJ_FIBER && !IS_CLASS(callee))) {
                    operandError(vm, "Can only call functions and fibers", callee, argCount, NULL);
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
                    operandError(vm, "A class can only inherit from a class", PEEK1(), 0, NULL);
                    goto handleError;
                }
                ObjClass *parent = AS_CLASS(PEEK1());
                if (!noxMapSetParent(vm, &klass->map, &parent->map)) {
                    runtimeError(vm, "overflow", "Too many classes inherit from one another");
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
                    runtimeError(vm, "name", "%s already has '%s'", klass->name->chars, AS_STRING(name)->chars);
                    goto handleError;
                }
                if (!noxMapRoom(vm, &klass->map)) {
                    runtimeError(vm, "memory", "%s", noxOutOfMemory);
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
                    runtimeError(vm, "name", "%s already has '%s'", klass->name->chars, AS_STRING(name)->chars);
                    goto handleError;
                }
                if (klass->fields->live >= NOX_MAX_FIELDS) {
                    runtimeError(vm, "overflow", "Too many fields in %s", klass->name->chars);
                    goto handleError;
                }
                if (!noxMapRoom(vm, klass->fields)) {
                    runtimeError(vm, "memory", "%s", noxOutOfMemory);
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
                    runtimeError(vm, "memory", "%s", noxOutOfMemory);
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
                raiseValue(vm, PEEK1(), "error");
                goto handleError;
            }
            CASE(OP_HOOK) {
                // Only in scripts compiled under nox_set_debug: a function
                // was entered, a statement starts or a function is about
                // to return.
                uint8_t event = READ_BYTE();
                if (vm->hookMask & event) {
                    SYNC_IP();
                    runHook(vm, event);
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
                vm->frameCount--;
                while (vm->handlerCount > 0 && vm->handlers[vm->handlerCount - 1].frameCount > vm->frameCount) {
                    vm->handlerCount--;
                }
                vm->stackTop = frame->slots;
                if (NOX_UNLIKELY(vm->frameCount <= vm->returnStop)) {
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
                        SYNC_IP(), runtimeError(vm, "type", "'%s' is not the name of a type", name);
                        goto handleError;
                    }
                    bool is = strcmp(noxKindName(vm, -2), name) == 0;
                    DROP();
                    vm->stackTop[-1] = BOOL_VAL(is);
                    DISPATCH();
                }
                if (!IS_CLASS(PEEK1())) {
                    SYNC_IP(), operandError(vm, "The right side of 'is' must be a class or the name of a type", PEEK1(), 0, NULL);
                    goto handleError;
                }
                bool is = false;
                if (IS_OBJECT(PEEK2())) {
                    for (ObjMap *klass = AS_MAP(PEEK2())->parent; klass != NULL && !is; klass = klass->parent) {
                        is = klass == AS_MAP(PEEK1());
                    }
                }
                DROP();
                vm->stackTop[-1] = BOOL_VAL(is);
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
                        SYNC_IP(), operandError(vm, "Only a string can be looked for in a string", value, 1, "left operand");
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
                    SYNC_IP(), operandError(vm, "Can only look in lists, maps, strings and ranges", container, 0, "right operand");
                    goto handleError;
                }
                DROP();
                vm->stackTop[-1] = BOOL_VAL(found);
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
                    SYNC_IP(), runtimeError(vm, "fiber", "Cannot yield outside of a fiber");
                    goto handleError;
                }
                if (baseFrame != 0) {
                    SYNC_IP(), runtimeError(vm, "fiber", "Cannot yield across a native call");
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

                    vm->frameCount--;
                    // Returning from inside try blocks leaves them.
                    while (vm->handlerCount > 0 && vm->handlers[vm->handlerCount - 1].frameCount > vm->frameCount) {
                        vm->handlerCount--;
                    }
                    vm->stackTop = frame->slots;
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
                    if (NOX_UNLIKELY(vm->frameCount <= vm->returnStop)) {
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
    if (vm->frameCount == baseFrame) {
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
    if (!vm->uncatchable && vm->handlerCount > 0 && vm->handlers[vm->handlerCount - 1].frameCount > baseFrame) {
        TryHandler *handler = &vm->handlers[--vm->handlerCount];
        closeUpvalues(vm, vm->stack + handler->stackSlot);
        vm->frameCount = handler->frameCount;
        noxStackUnwound(vm);
        vm->stackTop = vm->stack + handler->stackSlot;
        vm->frames[vm->frameCount - 1].ip = handler->ip;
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

    int calleeSlot = (int)(vm->stackTop - vm->stack) - argCount - 1;
    int baseFrame = vm->frameCount;
    int savedApiStart = vm->apiStart;

    bool ok = false;
    if (!ready) {
        stopScript(vm, "memory", "Out of memory");
    } else {
        ok = callValue(vm, vm->stack[calleeSlot], argCount);
        if (ok && vm->frameCount > baseFrame) {
            ok = run(vm, baseFrame) == NOX_OK;
        }
    }

    if (!ok) {
        // Unwind everything this call started.
        closeUpvalues(vm, vm->stack + calleeSlot);
        vm->frameCount = baseFrame;
        noxStackUnwound(vm);
        vm->stackTop = vm->stack + calleeSlot;
        while (vm->handlerCount > 0 && vm->handlers[vm->handlerCount - 1].frameCount > baseFrame) {
            vm->handlerCount--;
        }
        vm->apiStart = savedApiStart;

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

    *vm->stackTop++ = OBJ_VAL(function);
    ObjClosure *closure = noxNewClosure(vm, function);
    vm->stackTop[-1] = OBJ_VAL(closure);

    return NOX_OK;
}

NoxResult noxInterpret(VM *vm, const char *identifier, const char *source) {
    NoxResult result = noxLoad(vm, identifier, source);
    if (result != NOX_OK) {
        return result;
    }

    result = noxCall(vm, 0);
    if (result == NOX_OK) {
        vm->stackTop--;  // The script's return value.
    }

    return result;
}

/* Debugging */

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
    if (level < 0 || level >= vm->frameCount) {
        return NULL;
    }
    return &vm->frames[vm->frameCount - 1 - level];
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
    *vm->stackTop++ = frame->slots[local->slot];
    return local->name->chars;
}

bool nox_set_local(NoxVM *vm, int level, int index) {
    if (vm->stackTop - vm->stack <= vm->apiStart) {
        return false;
    }
    CallFrame *frame = frameAt(vm, level);
    LocalInfo *local = frame != NULL && index >= 0 ? localAt(frame, index) : NULL;
    Value value = *--vm->stackTop;
    if (local == NULL) {
        return false;
    }
    frame->slots[local->slot] = value;
    return true;
}
