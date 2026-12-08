/* The standard library: base functions (type, str, num, assert) and the
   built-in modules math, string, list, map and gc, which scripts load with
   `import name;`. */

#include <limits.h>
#include <math.h>

#include "memory.h"
#include "vm.h"

typedef struct {
    const char *name;
    NoxCFunction function;
    // How many arguments it takes; a max of -1 is any number.
    int min;
    int max;
} LibFunction;

// Pushes a map of [functions], named "module.function" for error messages.
// The caller adds anything else and registers it with nox_register_module.
static void newModule(NoxVM *vm, const char *module, const LibFunction *functions) {
    nox_new_map(vm);
    for (const LibFunction *f = functions; f->name != NULL; f++) {
        char qualified[64];
        snprintf(qualified, sizeof(qualified), "%s.%s", module, f->name);
        nox_push_cfunction(vm, f->function, qualified);
        nox_set_arity(vm, -1, f->min, f->max);
        nox_set_field(vm, -2, f->name);
    }
}

/* Argument helpers */

static Value argument(NoxVM *vm, int arg) {
    Value *slot = noxApiSlot(vm, arg);
    return slot != NULL ? *slot : NIL_VAL;
}

// Whether there is memory for [bytes] more; raises an error if not. Large
// results are checked like this before they are built (see memory.c).
static bool room(NoxVM *vm, size_t bytes) {
    if (noxCanAllocate(vm, bytes)) {
        return true;
    }
    nox_error_kind(vm, "memory", "Out of memory");
    return false;
}

// The same for [extra] more items in a list.
static bool listRoom(NoxVM *vm, ObjList *list, int extra) {
    if (noxValueArrayRoom(vm, &list->items, extra)) {
        return true;
    }
    nox_error_kind(vm, "memory", "Out of memory");
    return false;
}

static ObjList *checkList(NoxVM *vm, int arg) {
    Value value = argument(vm, arg);
    if (!IS_LIST(value)) {
        nox_error_kind(vm, "argument", "Bad argument #%d to '%s' (list expected, got %s)", arg, vm->native->identifier->chars, nox_type_name(nox_type(vm, arg)));
        return NULL;
    }
    return AS_LIST(value);
}

static ObjMap *checkMap(NoxVM *vm, int arg) {
    Value value = argument(vm, arg);
    if (!IS_MAP(value)) {
        nox_error_kind(vm, "argument", "Bad argument #%d to '%s' (map expected, got %s)", arg, vm->native->identifier->chars, nox_type_name(nox_type(vm, arg)));
        return NULL;
    }
    return AS_MAP(value);
}

static bool checkInteger(NoxVM *vm, int arg, int *result) {
    double number = nox_check_number(vm, arg);
    if (vm->errorState != ERROR_NONE) {
        return false;
    }
    if (number != floor(number) || number < -2147483647.0 || number > 2147483647.0) {
        nox_error_kind(vm, "argument", "Bad argument #%d to '%s' (integer expected)", arg, vm->native->identifier->chars);
        return false;
    }
    *result = (int)number;
    return true;
}

// An optional integer argument: [fallback] when missing or nil.
static bool optInteger(NoxVM *vm, int arg, int fallback, int *result) {
    if (nox_type(vm, arg) <= NOX_TYPE_NIL) {
        *result = fallback;
        return true;
    }
    return checkInteger(vm, arg, result);
}

// Resolves a possibly negative position against [count], clamped to
// [0, count]: the convention of slices.
static int clampPosition(int position, int count) {
    if (position < 0) {
        position += count;
    }
    if (position < 0) {
        return 0;
    }
    return position > count ? count : position;
}

static void pushValue(NoxVM *vm, Value value) {
    noxPush(vm, value);
}

/* Base */

static int typeNative(NoxVM *vm, int argc) {
    // To a script a class and an object are kinds of their own; to the
    // host both are maps (NOX_TYPE_MAP).
    Value value = argument(vm, 1);
    if (IS_MAP(value) && AS_MAP(value)->kind != MAP_PLAIN) {
        nox_push_string(vm, AS_MAP(value)->kind == MAP_CLASS ? "class" : "object");
        return 1;
    }
    nox_push_string(vm, nox_type_name(nox_type(vm, 1) == NOX_TYPE_NONE ? NOX_TYPE_NIL : nox_type(vm, 1)));
    return 1;
}

static int strNative(NoxVM *vm, int argc) {
    nox_stringify(vm, 1, NULL);
    return 1;
}

// num(value): the number a string spells (nil if it is not one), or the
// number itself.
static int numNative(NoxVM *vm, int argc) {
    if (nox_is_number(vm, 1)) {
        nox_push_value(vm, 1);
        return 1;
    }

    size_t length;
    const char *chars = nox_to_string(vm, 1, &length);
    if (chars == NULL || length == 0) {
        nox_push_nil(vm);
        return 1;
    }

    char *end;
    double number = strtod(chars, &end);
    while (*end == ' ' || *end == '\t' || *end == '\n' || *end == '\r') {
        end++;
    }
    if (end != chars + length || chars[0] == ' ' || chars[0] == '\t' || chars[0] == '\n') {
        nox_push_nil(vm);
    } else {
        nox_push_number(vm, number);
    }
    return 1;
}

// assert(condition, message): raises an error when the condition is falsy.
static int assertNative(NoxVM *vm, int argc) {
    if (nox_to_bool(vm, 1)) {
        nox_push_value(vm, 1);
        return 1;
    }
    if (argc >= 2) {
        nox_push_value(vm, 2);
        return nox_raise_kind(vm, "assert");
    }
    return nox_error_kind(vm, "assert", "Assertion failed");
}

// fiber(fn): a fiber that runs [fn], a function taking at most 1 argument.
static int fiberNative(NoxVM *vm, int argc) {
    if (!nox_new_fiber(vm, 1)) {
        return nox_error_kind(vm, "argument", "Bad argument #1 to 'fiber' (function of at most 1 parameter expected)");
    }
    return 1;
}

// done(fiber): whether the fiber has finished.
static int doneNative(NoxVM *vm, int argc) {
    if (!nox_is_fiber(vm, 1)) {
        return nox_error_kind(vm, "argument", "Bad argument #1 to 'done' (fiber expected, got %s)", nox_type_name(nox_type(vm, 1)));
    }
    nox_push_bool(vm, nox_fiber_done(vm, 1));
    return 1;
}

/* math */

static int mathAbs(NoxVM *vm, int argc) {
    nox_push_number(vm, fabs(nox_check_number(vm, 1)));
    return 1;
}

static int mathFloor(NoxVM *vm, int argc) {
    nox_push_number(vm, floor(nox_check_number(vm, 1)));
    return 1;
}

static int mathCeil(NoxVM *vm, int argc) {
    nox_push_number(vm, ceil(nox_check_number(vm, 1)));
    return 1;
}

// Rounds half away from zero.
static int mathRound(NoxVM *vm, int argc) {
    double x = nox_check_number(vm, 1);
    nox_push_number(vm, x < 0 ? -floor(-x + 0.5) : floor(x + 0.5));
    return 1;
}

static int mathSqrt(NoxVM *vm, int argc) {
    nox_push_number(vm, sqrt(nox_check_number(vm, 1)));
    return 1;
}

static int mathSin(NoxVM *vm, int argc) {
    nox_push_number(vm, sin(nox_check_number(vm, 1)));
    return 1;
}

static int mathCos(NoxVM *vm, int argc) {
    nox_push_number(vm, cos(nox_check_number(vm, 1)));
    return 1;
}

static int mathTan(NoxVM *vm, int argc) {
    nox_push_number(vm, tan(nox_check_number(vm, 1)));
    return 1;
}

static int mathAsin(NoxVM *vm, int argc) {
    nox_push_number(vm, asin(nox_check_number(vm, 1)));
    return 1;
}

static int mathAcos(NoxVM *vm, int argc) {
    nox_push_number(vm, acos(nox_check_number(vm, 1)));
    return 1;
}

// atan(y) or atan(y, x).
static int mathAtan(NoxVM *vm, int argc) {
    double y = nox_check_number(vm, 1);
    nox_push_number(vm, argc >= 2 ? atan2(y, nox_check_number(vm, 2)) : atan(y));
    return 1;
}

static int mathExp(NoxVM *vm, int argc) {
    nox_push_number(vm, exp(nox_check_number(vm, 1)));
    return 1;
}

// log(x) is the natural logarithm; log(x, base) any other.
static int mathLog(NoxVM *vm, int argc) {
    double x = nox_check_number(vm, 1);
    nox_push_number(vm, argc >= 2 ? log(x) / log(nox_check_number(vm, 2)) : log(x));
    return 1;
}

static int minMax(NoxVM *vm, int argc, bool isMax) {
    if (argc == 0) {
        return nox_error_kind(vm, "argument", "Bad argument #1 to '%s' (number expected, got no value)", vm->native->identifier->chars);
    }
    double result = nox_check_number(vm, 1);
    for (int i = 2; i <= argc; i++) {
        double x = nox_check_number(vm, i);
        if (isMax ? x > result : x < result) {
            result = x;
        }
    }
    nox_push_number(vm, result);
    return 1;
}

static int mathMin(NoxVM *vm, int argc) {
    return minMax(vm, argc, false);
}

static int mathMax(NoxVM *vm, int argc) {
    return minMax(vm, argc, true);
}

static int mathClamp(NoxVM *vm, int argc) {
    double x = nox_check_number(vm, 1);
    double low = nox_check_number(vm, 2);
    double high = nox_check_number(vm, 3);
    nox_push_number(vm, x < low ? low : (x > high ? high : x));
    return 1;
}

// xorshift64*: small, fast and good enough for scripting.
static uint64_t nextRandom(VM *vm) {
    uint64_t x = vm->randomState;
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    vm->randomState = x;
    return x * 0x2545F4914F6CDD1DULL;
}

// random() in [0, 1); random(n) an integer in [0, n); random(m, n) an
// integer in [m, n].
static int mathRandom(NoxVM *vm, int argc) {
    double unit = (double)(nextRandom(vm) >> 11) * (1.0 / 9007199254740992.0);

    if (argc == 0) {
        nox_push_number(vm, unit);
        return 1;
    }

    int low = 0, high;
    if (argc == 1) {
        if (!checkInteger(vm, 1, &high)) {
            return 0;
        }
        high--;
    } else if (!checkInteger(vm, 1, &low) || !checkInteger(vm, 2, &high)) {
        return 0;
    }
    if (high < low) {
        return nox_error_kind(vm, "argument", "Empty range in '%s'", vm->native->identifier->chars);
    }

    nox_push_number(vm, low + floor(unit * ((double)high - low + 1)));
    return 1;
}

static int mathSeed(NoxVM *vm, int argc) {
    double seed = nox_check_number(vm, 1);
    uint64_t bits;
    memcpy(&bits, &seed, sizeof(bits));
    vm->randomState = bits ^ 0x9e3779b97f4a7c15ULL;
    if (vm->randomState == 0) {
        vm->randomState = 0x9e3779b97f4a7c15ULL;
    }
    return 0;
}

static const LibFunction mathFunctions[] = {
    {"abs", mathAbs, 1, 1},
    {"floor", mathFloor, 1, 1},
    {"ceil", mathCeil, 1, 1},
    {"round", mathRound, 1, 1},
    {"sqrt", mathSqrt, 1, 1},
    {"sin", mathSin, 1, 1},
    {"cos", mathCos, 1, 1},
    {"tan", mathTan, 1, 1},
    {"asin", mathAsin, 1, 1},
    {"acos", mathAcos, 1, 1},
    {"atan", mathAtan, 1, 2},
    {"exp", mathExp, 1, 1},
    {"log", mathLog, 1, 2},
    {"min", mathMin, 1, -1},
    {"max", mathMax, 1, -1},
    {"clamp", mathClamp, 3, 3},
    {"random", mathRandom, 0, 2},
    {"seed", mathSeed, 1, 1},
    {NULL, NULL, 0, 0},
};

/* string */

static ObjString *checkString(NoxVM *vm, int arg) {
    nox_check_string(vm, arg, NULL);
    if (vm->errorState != ERROR_NONE) {
        return NULL;
    }
    return AS_STRING(argument(vm, arg));
}

static void pushChars(NoxVM *vm, const char *chars, int length) {
    nox_push_lstring(vm, chars, (size_t)length);
}

// sub(s, start, end): the characters from start up to (not including) end.
// Negative positions count from the end; end defaults to the length.
static int stringSub(NoxVM *vm, int argc) {
    ObjString *s = checkString(vm, 1);
    int start, end;
    if (s == NULL || !checkInteger(vm, 2, &start) || !optInteger(vm, 3, s->length, &end)) {
        return 0;
    }
    start = clampPosition(start, s->length);
    end = clampPosition(end, s->length);
    pushChars(vm, s->chars + start, end > start ? end - start : 0);
    return 1;
}

// find(s, part, start): the position of the first `part` at or after start,
// or nil.
static int stringFind(NoxVM *vm, int argc) {
    ObjString *s = checkString(vm, 1);
    ObjString *part = checkString(vm, 2);
    int start;
    if (s == NULL || part == NULL || !optInteger(vm, 3, 0, &start)) {
        return 0;
    }
    start = clampPosition(start, s->length);

    for (int i = start; i + part->length <= s->length; i++) {
        if (memcmp(s->chars + i, part->chars, part->length) == 0) {
            nox_push_number(vm, i);
            return 1;
        }
    }
    nox_push_nil(vm);
    return 1;
}

static int changeCase(NoxVM *vm, bool upper) {
    ObjString *s = checkString(vm, 1);
    if (s == NULL) {
        return 0;
    }
    if (!room(vm, (size_t)s->length + 1)) {
        return 0;
    }
    char *chars = ALLOCATE_ARRAY(vm, char, s->length + 1);
    for (int i = 0; i < s->length; i++) {
        char c = s->chars[i];
        if (upper && c >= 'a' && c <= 'z') {
            c = (char)(c - 'a' + 'A');
        } else if (!upper && c >= 'A' && c <= 'Z') {
            c = (char)(c - 'A' + 'a');
        }
        chars[i] = c;
    }
    chars[s->length] = '\0';
    pushValue(vm, OBJ_VAL(noxTakeString(vm, chars, s->length)));
    return 1;
}

static int stringUpper(NoxVM *vm, int argc) {
    return changeCase(vm, true);
}

static int stringLower(NoxVM *vm, int argc) {
    return changeCase(vm, false);
}

static bool isSpace(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
}

static int stringTrim(NoxVM *vm, int argc) {
    ObjString *s = checkString(vm, 1);
    if (s == NULL) {
        return 0;
    }
    int start = 0, end = s->length;
    while (start < end && isSpace(s->chars[start])) {
        start++;
    }
    while (end > start && isSpace(s->chars[end - 1])) {
        end--;
    }
    pushChars(vm, s->chars + start, end - start);
    return 1;
}

// split(s, separator): a list of the parts between separators. An empty
// separator splits into characters.
static int stringSplit(NoxVM *vm, int argc) {
    ObjString *s = checkString(vm, 1);
    ObjString *separator = checkString(vm, 2);
    if (s == NULL || separator == NULL) {
        return 0;
    }

    nox_new_list(vm);
    int list = nox_get_top(vm);

    if (separator->length == 0) {
        for (int i = 0; i < s->length; i++) {
            pushChars(vm, s->chars + i, 1);
            nox_append(vm, list);
        }
        return 1;
    }

    // Jump from one occurrence of the separator's first byte to the next.
    int start = 0;
    int last = s->length - separator->length;
    for (int i = 0; i <= last;) {
        const char *found = (const char *)memchr(s->chars + i, separator->chars[0], (size_t)(last - i + 1));
        if (found == NULL) {
            break;
        }
        i = (int)(found - s->chars);
        if (separator->length == 1 || memcmp(found, separator->chars, (size_t)separator->length) == 0) {
            pushChars(vm, s->chars + start, i - start);
            nox_append(vm, list);
            i += separator->length;
            start = i;
        } else {
            i++;
        }
    }
    pushChars(vm, s->chars + start, s->length - start);
    nox_append(vm, list);
    return 1;
}

// join(list, separator): the string forms of the items, separated.
static int stringJoin(NoxVM *vm, int argc) {
    ObjList *list = checkList(vm, 1);
    if (list == NULL) {
        return 0;
    }
    size_t separatorLength = 0;
    const char *separator = argc >= 2 ? nox_check_string(vm, 2, &separatorLength) : "";
    if (vm->errorState != ERROR_NONE) {
        return 0;
    }

    int count = list->items.count;

    // A list of strings (the usual case) needs no conversions: measure it
    // and copy the parts straight into the result.
    bool allStrings = true;
    size_t total = 0;
    for (int i = 0; i < count; i++) {
        if (!IS_STRING(list->items.values[i])) {
            allStrings = false;
            break;
        }
        total += (size_t)AS_STRING(list->items.values[i])->length + (i > 0 ? separatorLength : 0);
    }
    if (allStrings) {
        if (total > INT_MAX) {
            return nox_error_kind(vm, "overflow", "List too long to join");
        }
        // The list and the separator are arguments, so they stay alive
        // if this allocation collects.
        if (!room(vm, total + 1)) {
            return 0;
        }
        char *joined = ALLOCATE_ARRAY(vm, char, total + 1);
        size_t end = 0;
        for (int i = 0; i < count; i++) {
            if (i > 0) {
                memcpy(joined + end, separator, separatorLength);
                end += separatorLength;
            }
            ObjString *part = AS_STRING(list->items.values[i]);
            memcpy(joined + end, part->chars, (size_t)part->length);
            end += (size_t)part->length;
        }
        joined[total] = '\0';
        pushValue(vm, OBJ_VAL(noxTakeString(vm, joined, (int)total)));
        return 1;
    }

    // Otherwise stringify every item first (each stays on the stack), then
    // copy.
    if (!nox_check_stack(vm, count + 2)) {
        return nox_error_kind(vm, "overflow", "List too long to join");
    }
    int first = nox_get_top(vm) + 1;
    size_t length = 0;
    for (int i = 0; i < count && i < list->items.count; i++) {
        pushValue(vm, list->items.values[i]);
        nox_stringify(vm, -1, NULL);
        vm->stackTop[-2] = vm->stackTop[-1];
        vm->stackTop--;
        length += (size_t)AS_STRING(vm->stackTop[-1])->length + (i > 0 ? separatorLength : 0);
    }
    int parts = nox_get_top(vm) - first + 1;

    if (length > INT_MAX) {
        return nox_error_kind(vm, "overflow", "List too long to join");
    }
    if (!room(vm, length + 1)) {
        return 0;
    }
    char *chars = ALLOCATE_ARRAY(vm, char, length + 1);
    size_t at = 0;
    for (int i = 0; i < parts; i++) {
        if (i > 0) {
            memcpy(chars + at, separator, separatorLength);
            at += separatorLength;
        }
        ObjString *part = AS_STRING(argument(vm, first + i));
        memcpy(chars + at, part->chars, part->length);
        at += part->length;
    }
    chars[length] = '\0';

    ObjString *result = noxTakeString(vm, chars, (int)length);
    pushValue(vm, OBJ_VAL(result));
    return 1;
}

static int stringRep(NoxVM *vm, int argc) {
    ObjString *s = checkString(vm, 1);
    int times;
    if (s == NULL || !checkInteger(vm, 2, &times)) {
        return 0;
    }
    if (times <= 0 || s->length == 0) {
        nox_push_string(vm, "");
        return 1;
    }
    if ((double)s->length * times > NOX_MAX_STRING) {
        return nox_error_kind(vm, "overflow", "Resulting string too large");
    }

    int length = s->length * times;
    if (!room(vm, (size_t)length + 1)) {
        return 0;
    }
    char *chars = ALLOCATE_ARRAY(vm, char, length + 1);
    for (int i = 0; i < times; i++) {
        memcpy(chars + i * s->length, s->chars, s->length);
    }
    chars[length] = '\0';
    pushValue(vm, OBJ_VAL(noxTakeString(vm, chars, length)));
    return 1;
}

static int stringStarts(NoxVM *vm, int argc) {
    ObjString *s = checkString(vm, 1);
    ObjString *prefix = checkString(vm, 2);
    if (s == NULL || prefix == NULL) {
        return 0;
    }
    nox_push_bool(vm, prefix->length <= s->length && memcmp(s->chars, prefix->chars, prefix->length) == 0);
    return 1;
}

static int stringEnds(NoxVM *vm, int argc) {
    ObjString *s = checkString(vm, 1);
    ObjString *suffix = checkString(vm, 2);
    if (s == NULL || suffix == NULL) {
        return 0;
    }
    nox_push_bool(vm, suffix->length <= s->length && memcmp(s->chars + s->length - suffix->length, suffix->chars, suffix->length) == 0);
    return 1;
}

// replace(s, old, new): every `old` replaced by `new`.
static int stringReplace(NoxVM *vm, int argc) {
    ObjString *s = checkString(vm, 1);
    ObjString *from = checkString(vm, 2);
    ObjString *to = checkString(vm, 3);
    if (s == NULL || from == NULL || to == NULL) {
        return 0;
    }
    if (from->length == 0) {
        return nox_error_kind(vm, "argument", "Bad argument #2 to 'string.replace' (empty string)");
    }

    int count = 0;
    for (int i = 0; i + from->length <= s->length;) {
        if (memcmp(s->chars + i, from->chars, from->length) == 0) {
            count++;
            i += from->length;
        } else {
            i++;
        }
    }

    double newLength = (double)s->length + (double)count * (to->length - from->length);
    if (newLength > NOX_MAX_STRING) {
        return nox_error_kind(vm, "overflow", "Resulting string too large");
    }
    int length = (int)newLength;
    if (!room(vm, (size_t)length + 1)) {
        return 0;
    }
    char *chars = ALLOCATE_ARRAY(vm, char, length + 1);
    int at = 0;
    for (int i = 0; i < s->length;) {
        if (i + from->length <= s->length && memcmp(s->chars + i, from->chars, from->length) == 0) {
            memcpy(chars + at, to->chars, to->length);
            at += to->length;
            i += from->length;
        } else {
            chars[at++] = s->chars[i++];
        }
    }
    chars[length] = '\0';
    pushValue(vm, OBJ_VAL(noxTakeString(vm, chars, length)));
    return 1;
}

// byte(s, position): the byte value at a position (default 0), or nil.
static int stringByte(NoxVM *vm, int argc) {
    ObjString *s = checkString(vm, 1);
    int position;
    if (s == NULL || !optInteger(vm, 2, 0, &position)) {
        return 0;
    }
    if (position < 0) {
        position += s->length;
    }
    if (position < 0 || position >= s->length) {
        nox_push_nil(vm);
    } else {
        nox_push_number(vm, (unsigned char)s->chars[position]);
    }
    return 1;
}

// char(byte, ...): a string of the given byte values.
static int stringChar(NoxVM *vm, int argc) {
    char *chars = ALLOCATE_ARRAY(vm, char, argc + 1);
    for (int i = 1; i <= argc; i++) {
        int byte = 0;
        if (!checkInteger(vm, i, &byte) || byte < 0 || byte > 255) {
            FREE_ARRAY(vm, char, chars, argc + 1);
            if (vm->errorState == ERROR_NONE) {
                nox_error_kind(vm, "argument", "Bad argument #%d to 'string.char' (value out of range)", i);
            }
            return 0;
        }
        chars[i - 1] = (char)byte;
    }
    chars[argc] = '\0';
    pushValue(vm, OBJ_VAL(noxTakeString(vm, chars, argc)));
    return 1;
}

static const LibFunction stringFunctions[] = {
    {"sub", stringSub, 2, 3},
    {"find", stringFind, 2, 3},
    {"upper", stringUpper, 1, 1},
    {"lower", stringLower, 1, 1},
    {"trim", stringTrim, 1, 1},
    {"split", stringSplit, 2, 2},
    {"join", stringJoin, 1, 2},
    {"rep", stringRep, 2, 2},
    {"starts", stringStarts, 2, 2},
    {"ends", stringEnds, 2, 2},
    {"replace", stringReplace, 3, 3},
    {"byte", stringByte, 1, 2},
    {"char", stringChar, 0, -1},
    {NULL, NULL, 0, 0},
};

/* list */

// push(list, value, ...): appends and returns the list.
static int listPush(NoxVM *vm, int argc) {
    ObjList *list = checkList(vm, 1);
    if (list == NULL) {
        return 0;
    }
    if (!listRoom(vm, list, argc - 1)) {
        return 0;
    }
    for (int i = 2; i <= argc; i++) {
        noxWriteValueArray(vm, &list->items, argument(vm, i));
    }
    nox_push_value(vm, 1);
    return 1;
}

// pop(list): removes and returns the last item (nil when empty).
static int listPop(NoxVM *vm, int argc) {
    ObjList *list = checkList(vm, 1);
    if (list == NULL) {
        return 0;
    }
    if (list->items.count == 0) {
        nox_push_nil(vm);
        return 1;
    }
    pushValue(vm, list->items.values[--list->items.count]);
    return 1;
}

// insert(list, position, value): inserts before position (#list appends).
static int listInsert(NoxVM *vm, int argc) {
    ObjList *list = checkList(vm, 1);
    int position;
    if (list == NULL || !checkInteger(vm, 2, &position)) {
        return 0;
    }
    int count = list->items.count;
    int given = position;
    if (position < 0) {
        position += count;
    }
    if (position < 0 || position > count) {
        return nox_error_kind(vm, "index", "List index %d out of bounds (length %d)", given, count);
    }

    if (!listRoom(vm, list, 1)) {
        return 0;
    }
    noxWriteValueArray(vm, &list->items, NIL_VAL);  // Make room.
    Value *values = list->items.values;
    memmove(values + position + 1, values + position, sizeof(Value) * (count - position));
    noxBarrier(vm, argument(vm, 3));
    values[position] = argument(vm, 3);  // Items only moved toward the end.
    nox_push_value(vm, 1);
    return 1;
}

// remove(list, position): removes and returns the item at position.
static int listRemove(NoxVM *vm, int argc) {
    ObjList *list = checkList(vm, 1);
    int position;
    if (list == NULL || !checkInteger(vm, 2, &position)) {
        return 0;
    }
    int count = list->items.count;
    int given = position;
    if (position < 0) {
        position += count;
    }
    if (position < 0 || position >= count) {
        return nox_error_kind(vm, "index", "List index %d out of bounds (length %d)", given, count);
    }

    Value *values = list->items.values;
    pushValue(vm, values[position]);
    memmove(values + position, values + position + 1, sizeof(Value) * (count - position - 1));
    list->items.count--;
    noxListReordered(list);
    return 1;
}

// slice(list, start, end): a new list of the items from start up to (not
// including) end, like string.sub.
static int listSlice(NoxVM *vm, int argc) {
    ObjList *list = checkList(vm, 1);
    int start, end;
    if (list == NULL || !optInteger(vm, 2, 0, &start) || !optInteger(vm, 3, list->items.count, &end)) {
        return 0;
    }
    start = clampPosition(start, list->items.count);
    end = clampPosition(end, list->items.count);

    nox_new_list(vm);
    ObjList *result = AS_LIST(vm->stackTop[-1]);
    if (end > start && !listRoom(vm, result, end - start)) {
        return 0;
    }
    for (int i = start; i < end && i < list->items.count; i++) {
        noxWriteValueArray(vm, &result->items, list->items.values[i]);
    }
    return 1;
}

// concat(a, b): a new list with the items of both.
static int listConcat(NoxVM *vm, int argc) {
    ObjList *a = checkList(vm, 1);
    ObjList *b = checkList(vm, 2);
    if (a == NULL || b == NULL) {
        return 0;
    }
    nox_new_list(vm);
    ObjList *result = AS_LIST(vm->stackTop[-1]);
    int countA = a->items.count, countB = b->items.count;
    if ((int64_t)countA + countB > INT_MAX) {
        return nox_error_kind(vm, "overflow", "Resulting list too large");
    }
    if (!listRoom(vm, result, countA + countB)) {
        return 0;
    }
    for (int i = 0; i < countA; i++) {
        noxWriteValueArray(vm, &result->items, a->items.values[i]);
    }
    for (int i = 0; i < countB; i++) {
        noxWriteValueArray(vm, &result->items, b->items.values[i]);
    }
    return 1;
}

static int listReverse(NoxVM *vm, int argc) {
    ObjList *list = checkList(vm, 1);
    if (list == NULL) {
        return 0;
    }
    Value *values = list->items.values;
    for (int i = 0, j = list->items.count - 1; i < j; i++, j--) {
        Value swap = values[i];
        values[i] = values[j];
        values[j] = swap;
    }
    noxListReordered(list);
    nox_push_value(vm, 1);
    return 1;
}

static int findIndex(ObjList *list, Value value) {
    for (int i = 0; i < list->items.count; i++) {
        if (noxValuesEqual(list->items.values[i], value)) {
            return i;
        }
    }
    return -1;
}

// index(list, value): the position of the first equal item, or nil.
static int listIndex(NoxVM *vm, int argc) {
    ObjList *list = checkList(vm, 1);
    if (list == NULL) {
        return 0;
    }
    int index = findIndex(list, argument(vm, 2));
    if (index < 0) {
        nox_push_nil(vm);
    } else {
        nox_push_number(vm, index);
    }
    return 1;
}

static int listContains(NoxVM *vm, int argc) {
    ObjList *list = checkList(vm, 1);
    if (list == NULL) {
        return 0;
    }
    nox_push_bool(vm, findIndex(list, argument(vm, 2)) >= 0);
    return 1;
}

static int listCopy(NoxVM *vm, int argc) {
    ObjList *list = checkList(vm, 1);
    if (list == NULL) {
        return 0;
    }
    nox_new_list(vm);
    ObjList *result = AS_LIST(vm->stackTop[-1]);
    if (!listRoom(vm, result, list->items.count)) {
        return 0;
    }
    for (int i = 0; i < list->items.count; i++) {
        noxWriteValueArray(vm, &result->items, list->items.values[i]);
    }
    return 1;
}

// Compares two items for sort: 1 when a sorts before b, 0 when not, -1 on an
// error (already reported). With a comparator (at API index 2), calls it.
static int lessThan(NoxVM *vm, Value a, Value b, bool hasComparator) {
    if (hasComparator) {
        nox_push_value(vm, 2);
        pushValue(vm, a);
        pushValue(vm, b);
        if (nox_call(vm, 2) != NOX_OK) {
            return -1;
        }
        bool less = nox_to_bool(vm, -1);
        nox_pop(vm, 1);
        return less ? 1 : 0;
    }

    if (IS_NUMBER(a) && IS_NUMBER(b)) {
        return AS_NUMBER(a) < AS_NUMBER(b) ? 1 : 0;
    }
    if (IS_STRING(a) && IS_STRING(b)) {
        ObjString *x = AS_STRING(a);
        ObjString *y = AS_STRING(b);
        int length = x->length < y->length ? x->length : y->length;
        int order = memcmp(x->chars, y->chars, length);
        return order < 0 || (order == 0 && x->length < y->length) ? 1 : 0;
    }

    pushValue(vm, b);  // Merge sort asks whether the right one goes first.
    pushValue(vm, a);
    nox_error_kind(vm, "type", "Cannot compare %s with %s (pass a comparison function to sort)", nox_type_name(nox_type(vm, -2)), nox_type_name(nox_type(vm, -1)));
    return -1;
}

// Stable merge sort of [items] using [scratch]; both are lists kept on the
// stack, so the comparator may run arbitrary code (and collect garbage).
static bool mergeSort(NoxVM *vm, ObjList *items, ObjList *scratch, int low, int high, bool hasComparator) {
    if (high - low < 2) {
        return true;
    }
    int middle = low + (high - low) / 2;
    if (!mergeSort(vm, items, scratch, low, middle, hasComparator) || !mergeSort(vm, items, scratch, middle, high, hasComparator)) {
        return false;
    }

    int i = low, j = middle, k = low;
    while (i < middle && j < high) {
        // Take from the right only when it is strictly smaller: stable.
        int less = lessThan(vm, items->items.values[j], items->items.values[i], hasComparator);
        if (less < 0) {
            return false;
        }
        scratch->items.values[k++] = less ? items->items.values[j++] : items->items.values[i++];
    }
    while (i < middle) {
        scratch->items.values[k++] = items->items.values[i++];
    }
    while (j < high) {
        scratch->items.values[k++] = items->items.values[j++];
    }
    memcpy(items->items.values + low, scratch->items.values + low, sizeof(Value) * (high - low));
    noxListReordered(items);
    return true;
}

// sort(list, less): sorts in place, stably. Without `less`, numbers and
// strings sort in ascending order; `less(a, b)` returns whether a goes first.
static int listSort(NoxVM *vm, int argc) {
    ObjList *list = checkList(vm, 1);
    if (list == NULL) {
        return 0;
    }
    bool hasComparator = argc >= 2 && !nox_is_nil(vm, 2);

    // Sort copies, so a comparator that changes the list cannot break the
    // sort; the result replaces the list's items at the end.
    int count = list->items.count;
    nox_new_list(vm);
    ObjList *items = AS_LIST(vm->stackTop[-1]);
    nox_new_list(vm);
    ObjList *scratch = AS_LIST(vm->stackTop[-1]);
    // Both copies at once; a list grown item by item may end up with twice
    // the capacity it needs.
    if (!room(vm, (size_t)count * 4 * sizeof(Value))) {
        return 0;
    }
    for (int i = 0; i < count; i++) {
        noxWriteValueArray(vm, &items->items, list->items.values[i]);
        noxWriteValueArray(vm, &scratch->items, NIL_VAL);
    }

    if (!mergeSort(vm, items, scratch, 0, count, hasComparator)) {
        return 0;
    }

    list->items.count = 0;
    for (int i = 0; i < count; i++) {
        noxWriteValueArray(vm, &list->items, items->items.values[i]);
    }
    nox_push_value(vm, 1);
    return 1;
}

static const LibFunction listFunctions[] = {
    {"push", listPush, 1, -1},
    {"pop", listPop, 1, 1},
    {"insert", listInsert, 3, 3},
    {"remove", listRemove, 2, 2},
    {"slice", listSlice, 1, 3},
    {"concat", listConcat, 2, 2},
    {"reverse", listReverse, 1, 1},
    {"index", listIndex, 2, 2},
    {"contains", listContains, 2, 2},
    {"copy", listCopy, 1, 1},
    {"sort", listSort, 1, 2},
    {NULL, NULL, 0, 0},
};

/* map */

static int collect(NoxVM *vm, bool keys) {
    ObjMap *map = checkMap(vm, 1);
    if (map == NULL) {
        return 0;
    }
    nox_new_list(vm);
    ObjList *result = AS_LIST(vm->stackTop[-1]);
    if (!listRoom(vm, result, map->live)) {
        return 0;
    }
    int position = 0;
    Value key, value;
    while (noxMapNext(map, &position, &key, &value)) {
        noxWriteValueArray(vm, &result->items, keys ? key : value);
    }
    return 1;
}

static int mapKeys(NoxVM *vm, int argc) {
    return collect(vm, true);
}

static int mapValues(NoxVM *vm, int argc) {
    return collect(vm, false);
}

static int mapHas(NoxVM *vm, int argc) {
    ObjMap *map = checkMap(vm, 1);
    if (map == NULL) {
        return 0;
    }
    Value value;
    nox_push_bool(vm, noxMapGet(map, argument(vm, 2), &value));
    return 1;
}

// remove(map, key): removes a key and returns its value (nil if absent).
static int mapRemove(NoxVM *vm, int argc) {
    ObjMap *map = checkMap(vm, 1);
    if (map == NULL) {
        return 0;
    }
    Value key = argument(vm, 2);
    Value value;
    if (!noxMapGet(map, key, &value)) {
        value = NIL_VAL;
    }
    if (map->kind != MAP_PLAIN) {
        return nox_error_kind(vm, "argument", "Bad argument #1 to 'remove' (the fields of an object and the functions of a class stay)");
    }
    pushValue(vm, value);
    noxMapDelete(map, key);
    return 1;
}

static int mapCopy(NoxVM *vm, int argc) {
    ObjMap *map = checkMap(vm, 1);
    if (map == NULL) {
        return 0;
    }
    nox_new_map(vm);
    ObjMap *result = AS_MAP(vm->stackTop[-1]);
    int position = 0;
    Value key, value;
    while (noxMapNext(map, &position, &key, &value)) {
        if (result->entryCount == result->entryCapacity && !noxMapRoom(vm, result)) {
            return nox_error_kind(vm, "memory", "Out of memory");
        }
        noxMapSet(vm, result, key, value);
    }
    return 1;
}

static const LibFunction mapFunctions[] = {
    {"keys", mapKeys, 1, 1},
    {"values", mapValues, 1, 1},
    {"has", mapHas, 2, 2},
    {"remove", mapRemove, 2, 2},
    {"copy", mapCopy, 1, 1},
    {NULL, NULL, 0, 0},
};

/* gc module */

static int gcCollect(NoxVM *vm, int argc) {
    (void)argc;
    nox_gc_collect(vm);
    return 0;
}

// step(kilobytes) does a slice of collection sized like that much
// allocation; true when a cycle has finished.
static int gcStep(NoxVM *vm, int argc) {
    int kilobytes = 0;
    if (argc >= 1 && !nox_is_nil(vm, 1) && !checkInteger(vm, 1, &kilobytes)) {
        return 0;
    }
    nox_push_bool(vm, nox_gc_step(vm, kilobytes));
    return 1;
}

static int gcStop(NoxVM *vm, int argc) {
    (void)argc;
    nox_gc_stop(vm);
    return 0;
}

static int gcStart(NoxVM *vm, int argc) {
    (void)argc;
    nox_gc_start(vm);
    return 0;
}

static int gcBytes(NoxVM *vm, int argc) {
    (void)argc;
    nox_push_number(vm, (double)nox_gc_bytes(vm));
    return 1;
}

// tune(pause, stepMultiplier): nil or 0 leaves a setting as it is.
static int gcTune(NoxVM *vm, int argc) {
    int settings[2] = {0, 0};
    for (int i = 0; i < 2; i++) {
        if (argc > i && !nox_is_nil(vm, i + 1) && !checkInteger(vm, i + 1, &settings[i])) {
            return 0;
        }
    }
    nox_gc_tune(vm, settings[0], settings[1]);
    return 0;
}

static const LibFunction gcFunctions[] = {
    {"collect", gcCollect, 0, 0}, {"step", gcStep, 0, 1}, {"stop", gcStop, 0, 0}, {"start", gcStart, 0, 0}, {"bytes", gcBytes, 0, 0}, {"tune", gcTune, 0, 2}, {NULL, NULL, 0, 0},
};

void nox_open_libs(NoxVM *vm) {
    nox_open_base(vm);

    static const LibFunction globals[] = {
        {"type", typeNative, 1, 1},     {"str", strNative, 1, 1},     {"num", numNative, 1, 1},
        {"assert", assertNative, 1, 2}, {"fiber", fiberNative, 1, 1}, {"done", doneNative, 1, 1},
        {NULL, NULL, 0, 0},
    };
    for (const LibFunction *f = globals; f->name != NULL; f++) {
        nox_push_cfunction(vm, f->function, f->name);
        nox_set_arity(vm, -1, f->min, f->max);
        nox_set_global(vm, f->name);
    }

    newModule(vm, "math", mathFunctions);
    nox_push_number(vm, 3.14159265358979323846);
    nox_set_field(vm, -2, "pi");
    nox_push_number(vm, HUGE_VAL);
    nox_set_field(vm, -2, "huge");
    nox_push_number(vm, HUGE_VAL);
    nox_set_field(vm, -2, "inf");
    nox_push_number(vm, NAN);
    nox_set_field(vm, -2, "nan");
    nox_register_module(vm, "math");

    newModule(vm, "string", stringFunctions);
    nox_register_module(vm, "string");
    newModule(vm, "list", listFunctions);
    nox_register_module(vm, "list");
    newModule(vm, "map", mapFunctions);
    nox_register_module(vm, "map");
    newModule(vm, "gc", gcFunctions);
    nox_register_module(vm, "gc");
}
