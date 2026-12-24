#include "error.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "chunk.h"
#include "debugger.h"
#include "memory.h"

/* Raising */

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
    int count = traceFrames(vm, vm->fiber, vm->exec.frames, vm->exec.frameCount, out);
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
Value noxErrorField(VM *vm, ObjError *error, ObjString *name) {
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
    return !vm->uncatchable && vm->exec.handlerCount + vm->outerHandlers > 0;
}

static void writeReport(VM *vm, void *data) {
    (void)data;
    noxWriteReport(vm);
}

// Report an uncaught error through the error callback: the message, then
// the stack trace of where it was raised. The hook hears of it first
// (NOX_HOOK_ERROR), with the stack still as it was, and nox_get_error
// gives it the error.
static void reportError(VM *vm, ObjError *error) {
    if (vm->reporting && !vm->uncatchable && vm->exec.frameCount > 0) {
        vm->lastError = OBJ_VAL(error);
        noxWithWindow(vm, writeReport, NULL);
    }
    if ((vm->hookMask & NOX_HOOK_ERROR) && !vm->uncatchable && vm->exec.frameCount > 0) {
        vm->lastError = OBJ_VAL(error);
        noxRunHook(vm, NOX_HOOK_ERROR);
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
void noxRuntimeError(VM *vm, const char *kind, const char *message, ...) {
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
void noxRaiseValue(VM *vm, Value value, const char *kind) {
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

// Stop the script with an error that no try block catches.
void noxStopScript(VM *vm, const char *kind, const char *message) {
    vm->uncatchable = true;
    noxRuntimeError(vm, kind, "%s", message);
}

/* What an error says */

// How an error message refers to a value: "nil", "a string", "a list".
const char *noxDescribeType(Value value) {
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
    if (vm->exec.frameCount == 0) {
        return false;
    }

    CallFrame *frame = &vm->exec.frames[vm->exec.frameCount - 1];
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

        int target = noxJumpTarget(chunk, offset);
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
            snprintf(out, size, "global '%s'", vm->globalInfo[slot].name->chars);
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
void noxOperandError(VM *vm, const char *message, Value value, int depth, const char *role) {
    char origin[160];
    if (describeOrigin(vm, value, depth, origin, sizeof(origin))) {
        noxRuntimeError(vm, "type", "%s (%s is %s)", message, origin, noxDescribeType(value));
    } else if (role != NULL) {
        noxRuntimeError(vm, "type", "%s (%s is %s)", message, role, noxDescribeType(value));
    } else {
        noxRuntimeError(vm, "type", "%s (got %s)", message, noxDescribeType(value));
    }
}

// The error of a binary operator that takes numbers. Its right operand is on
// top of the stack and the left one below it.
void noxNumberOperandsError(VM *vm) {
    Value left = vm->exec.stackTop[-2];
    Value right = vm->exec.stackTop[-1];
    if (!IS_NUMBER(left)) {
        noxOperandError(vm, "Operands must be numbers", left, 1, "left operand");
    } else {
        noxOperandError(vm, "Operands must be numbers", right, 0, "right operand");
    }
}

// What `+` says to a string, the likely slip of `"a" + "b"`.
static const char addStringMessage[] = "Operands must be numbers, '..' joins strings";

// The error of `+`: as numberOperandsError, but a string with a string or
// a number is told what joins them.
void noxAddOperandsError(VM *vm) {
    Value left = vm->exec.stackTop[-2];
    Value right = vm->exec.stackTop[-1];
    bool text = (IS_STRING(left) || IS_STRING(right)) && (IS_STRING(left) || IS_NUMBER(left)) && (IS_STRING(right) || IS_NUMBER(right));
    if (!text) {
        noxNumberOperandsError(vm);
    } else if (!IS_NUMBER(left)) {
        noxOperandError(vm, addStringMessage, left, 1, "left operand");
    } else {
        noxOperandError(vm, addStringMessage, right, 0, "right operand");
    }
}

// The same for `+` and a constant number, which is not on the stack.
void noxAddConstError(VM *vm) {
    Value left = vm->exec.stackTop[-1];
    noxOperandError(vm, IS_STRING(left) ? addStringMessage : "Operands must be numbers", left, 0, "left operand");
}

// The error of an ordering comparison: it takes two numbers or two strings.
void noxComparisonError(VM *vm) {
    static const char message[] = "Operands must be two numbers or two strings";
    Value left = vm->exec.stackTop[-2];
    Value right = vm->exec.stackTop[-1];
    // A number and a string: the string is named, whichever side it is
    // on, as OP_LESS_CONST and the like do when the number is a constant.
    if ((!IS_NUMBER(left) && !IS_STRING(left)) || (IS_STRING(left) && IS_NUMBER(right))) {
        noxOperandError(vm, message, left, 1, "left operand");
    } else {
        noxOperandError(vm, message, right, 0, "right operand");
    }
}

// The error of `..`: it joins strings and numbers, two lists or two maps,
// nothing else.
void noxConcatError(VM *vm) {
    static const char message[] = "Operands must be two strings, two lists or two maps; a number counts as a string";
    Value left = vm->exec.stackTop[-2];
    Value right = vm->exec.stackTop[-1];
    // A map is only joined with a map.
    bool leftMap = IS_MAP(left) && AS_MAP(left)->kind == MAP_PLAIN;
    bool rightMap = IS_MAP(right) && AS_MAP(right)->kind == MAP_PLAIN;
    if ((leftMap || rightMap) && !IS_LIST(left) && !IS_LIST(right)) {
        static const char mapMessage[] = "A map can only be joined with a map";
        if (leftMap) {
            noxOperandError(vm, mapMessage, right, 0, "right operand");
        } else {
            noxOperandError(vm, mapMessage, left, 1, "left operand");
        }
        return;
    }
    // A list is only joined with a list.
    if (IS_LIST(left) || IS_LIST(right)) {
        static const char listMessage[] = "A list can only be joined with a list";
        if (IS_LIST(left)) {
            noxOperandError(vm, listMessage, right, 0, "right operand");
        } else {
            noxOperandError(vm, listMessage, left, 1, "left operand");
        }
        return;
    }
    // A number and a string: the string is named, whichever side it is
    // on, as OP_LESS_CONST and the like do when the number is a constant.
    if ((!IS_NUMBER(left) && !IS_STRING(left)) || (IS_STRING(left) && IS_NUMBER(right))) {
        noxOperandError(vm, message, left, 1, "left operand");
    } else {
        noxOperandError(vm, message, right, 0, "right operand");
    }
}

const char *noxArity(ArityText *text, int min, int max) {
    if (max >= 0 && max != min) {
        snprintf(text->chars, sizeof(text->chars), "%d to %d arguments", min, max);
    } else {
        snprintf(text->chars, sizeof(text->chars), "%s%d argument%s", max < 0 ? "at least " : "", min, min == 1 ? "" : "s");
    }
    return text->chars;
}

// The name a module was registered under. Only for error messages: it
// looks through every module.
const char *noxModuleName(VM *vm, ObjMap *map) {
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
void noxMemberError(VM *vm, ObjMap *map, Value key, const char *what) {
    if (map->kind == MAP_MODULE) {
        const char *module = noxModuleName(vm, map);
        if (IS_STRING(key)) {
            noxRuntimeError(vm, "name", "Module '%s' has no '%s'", module, AS_STRING(key)->chars);
        } else {
            noxRuntimeError(vm, "name", "Module '%s' has no such key", module);
        }
        return;
    }
    const char *name = noxClassOf(map)->name->chars;
    if (map->kind == MAP_CLASS) {
        what = "function";
    }
    if (IS_STRING(key)) {
        noxRuntimeError(vm, "name", "%s has no %s '%s'", name, what, AS_STRING(key)->chars);
    } else {
        noxRuntimeError(vm, "name", "%s has no such %s", name, what);
    }
}

// The error of reaching for a private member from outside the classes.
void noxPrivateError(VM *vm, ObjMap *map, Value key) {
    noxRuntimeError(vm, "name", "'%s' is private to %s", AS_STRING(key)->chars, noxClassOf(map)->name->chars);
}
