/* The string module: searching, splitting, joining and changing the case
   of strings; also the methods of strings (`"a"->upper()`).

   Uses the inside of the VM (lib.h): it builds its results in the memory
   of the new string itself, which the public API has no way to do. */

#include <limits.h>
#include <math.h>
#include <string.h>

#include "lib.h"

static ObjString *checkString(NoxVM *vm, int arg) {
    nox_check_string(vm, arg, NULL);
    if (vm->errorState != ERROR_NONE) {
        return NULL;
    }
    return AS_STRING(noxLibArgument(vm, arg));
}

static void pushChars(NoxVM *vm, const char *chars, int length) {
    nox_push_lstring(vm, chars, (size_t)length);
}

// find(s, part, start): the position of the first `part` at or after start,
// or nil.
static int stringFind(NoxVM *vm, int argc) {
    ObjString *s = checkString(vm, 1);
    ObjString *part = checkString(vm, 2);
    int start;
    if (s == NULL || part == NULL || !noxLibOptInteger(vm, 3, 0, &start)) {
        return 0;
    }
    start = noxLibClampPosition(start, s->length);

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
    if (!noxLibRoom(vm, (size_t)s->length + 1)) {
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
    noxLibPushValue(vm, OBJ_VAL(noxTakeString(vm, chars, s->length)));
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
    ObjList *list = noxLibCheckList(vm, 1);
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
        if (!noxLibRoom(vm, total + 1)) {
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
        noxLibPushValue(vm, OBJ_VAL(noxTakeString(vm, joined, (int)total)));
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
        noxLibPushValue(vm, list->items.values[i]);
        nox_stringify(vm, -1, NULL);
        vm->stackTop[-2] = vm->stackTop[-1];
        vm->stackTop--;
        length += (size_t)AS_STRING(vm->stackTop[-1])->length + (i > 0 ? separatorLength : 0);
    }
    int parts = nox_get_top(vm) - first + 1;

    if (length > INT_MAX) {
        return nox_error_kind(vm, "overflow", "List too long to join");
    }
    if (!noxLibRoom(vm, length + 1)) {
        return 0;
    }
    char *chars = ALLOCATE_ARRAY(vm, char, length + 1);
    size_t at = 0;
    for (int i = 0; i < parts; i++) {
        if (i > 0) {
            memcpy(chars + at, separator, separatorLength);
            at += separatorLength;
        }
        ObjString *part = AS_STRING(noxLibArgument(vm, first + i));
        memcpy(chars + at, part->chars, part->length);
        at += part->length;
    }
    chars[length] = '\0';

    ObjString *result = noxTakeString(vm, chars, (int)length);
    noxLibPushValue(vm, OBJ_VAL(result));
    return 1;
}

static int stringRep(NoxVM *vm, int argc) {
    ObjString *s = checkString(vm, 1);
    int times;
    if (s == NULL || !noxLibCheckInteger(vm, 2, &times)) {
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
    if (!noxLibRoom(vm, (size_t)length + 1)) {
        return 0;
    }
    char *chars = ALLOCATE_ARRAY(vm, char, length + 1);
    for (int i = 0; i < times; i++) {
        memcpy(chars + i * s->length, s->chars, s->length);
    }
    chars[length] = '\0';
    noxLibPushValue(vm, OBJ_VAL(noxTakeString(vm, chars, length)));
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
// pad(s, width, fill) makes the string at least [width] bytes long with
// copies of [fill] (a space, if left out) in front of it, or after it for
// a negative width: the way a width works in "%(x:5)". Only whole copies
// of [fill] are added.
static int stringPad(NoxVM *vm, int argc) {
    ObjString *s = checkString(vm, 1);
    int width;
    if (s == NULL || !noxLibCheckInteger(vm, 2, &width)) {
        return 0;
    }
    const char *fill = " ";
    int fillLength = 1;
    if (argc >= 3 && !nox_is_nil(vm, 3)) {
        ObjString *given = checkString(vm, 3);
        if (given == NULL) {
            return 0;
        }
        if (given->length == 0) {
            return nox_error_kind(vm, "argument", "Bad argument #3 to 'string.pad' (empty string)");
        }
        fill = given->chars;
        fillLength = given->length;
    }
    bool after = width < 0;
    double wanted = after ? -(double)width : (double)width;
    if (wanted > NOX_MAX_STRING) {
        return nox_error_kind(vm, "overflow", "Resulting string too large");
    }
    int copies = (int)wanted > s->length ? ((int)wanted - s->length) / fillLength : 0;
    if (copies == 0) {
        nox_push_value(vm, 1);
        return 1;
    }
    int length = s->length + copies * fillLength;
    if (!noxLibRoom(vm, (size_t)length + 1)) {
        return 0;
    }
    char *chars = ALLOCATE_ARRAY(vm, char, length + 1);
    char *at = chars;
    if (after) {
        memcpy(at, s->chars, s->length);
        at += s->length;
    }
    for (int i = 0; i < copies; i++) {
        memcpy(at, fill, fillLength);
        at += fillLength;
    }
    if (!after) {
        memcpy(at, s->chars, s->length);
    }
    chars[length] = '\0';
    noxLibPushValue(vm, OBJ_VAL(noxTakeString(vm, chars, length)));
    return 1;
}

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
    if (!noxLibRoom(vm, (size_t)length + 1)) {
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
    noxLibPushValue(vm, OBJ_VAL(noxTakeString(vm, chars, length)));
    return 1;
}

// byte(s, position): the byte value at a position (default 0), or nil.
static int stringByte(NoxVM *vm, int argc) {
    ObjString *s = checkString(vm, 1);
    int position;
    if (s == NULL || !noxLibOptInteger(vm, 2, 0, &position)) {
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
        if (!noxLibCheckInteger(vm, i, &byte) || byte < 0 || byte > 255) {
            FREE_ARRAY(vm, char, chars, argc + 1);
            if (vm->errorState == ERROR_NONE) {
                nox_error_kind(vm, "argument", "Bad argument #%d to 'string.char' (value out of range)", i);
            }
            return 0;
        }
        chars[i - 1] = (char)byte;
    }
    chars[argc] = '\0';
    noxLibPushValue(vm, OBJ_VAL(noxTakeString(vm, chars, argc)));
    return 1;
}

static const NoxFunction stringFunctions[] = {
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
    {"pad", stringPad, 2, 3},
    {"byte", stringByte, 1, 2},
    {"char", stringChar, 0, -1},
    {NULL, NULL, 0, 0},
};

void nox_open_string(NoxVM *vm) {
    nox_new_library(vm, "string", stringFunctions);
    nox_register_module(vm, "string");
}
