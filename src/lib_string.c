/* The string module: searching, splitting and changing the case
   of strings; also the methods of strings (`"a"->upper()`).

   Uses the inside of the VM (lib.h): it builds its results in the memory
   of the new string itself, which the public API has no way to do. */

#include <string.h>

#include "lib.h"

static void pushChars(NoxVM *vm, const char *chars, int length) {
    nox_push_lstring(vm, chars, (size_t)length);
}

// find(s, part, start): the position of the first `part` at or after start,
// or nil.
static int stringFind(NoxVM *vm, int argc) {
    ObjString *s = noxLibCheckString(vm, 1);
    ObjString *part = noxLibCheckString(vm, 2);
    int start;
    if (s == NULL || part == NULL || !noxLibOptInteger(vm, 3, 0, &start)) {
        return 0;
    }
    int position = noxFindInString(s, part, noxLibClampPosition(start, s->length));
    if (position < 0) {
        return 0;
    }
    nox_push_number(vm, position);
    return 1;
}

// The string with every letter of ASCII from [first] on, 26 of them, moved
// by [shift].
static int changeCase(NoxVM *vm, char first, int shift) {
    ObjString *s = noxLibCheckString(vm, 1);
    if (s == NULL) {
        return 0;
    }
    TextBuffer text = noxTextStart(vm);
    noxTextAppend(&text, s->chars, s->length);
    char *chars = text.chars;
    const int length = text.length;
    for (int i = 0; i < length; i++) {
        chars[i] = (char)(chars[i] + (chars[i] >= first && chars[i] < first + 26 ? shift : 0));
    }
    return noxLibPushText(&text);
}

static int stringUpper(NoxVM *vm, int argc) {
    return changeCase(vm, 'a', 'A' - 'a');
}

static int stringLower(NoxVM *vm, int argc) {
    return changeCase(vm, 'A', 'a' - 'A');
}

static bool isSpace(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
}

static int stringTrim(NoxVM *vm, int argc) {
    ObjString *s = noxLibCheckString(vm, 1);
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
    ObjString *s = noxLibCheckString(vm, 1);
    ObjString *separator = noxLibCheckString(vm, 2);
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

    int start = 0;
    for (int at; (at = noxFindInString(s, separator, start)) >= 0; start = at + separator->length) {
        pushChars(vm, s->chars + start, at - start);
        nox_append(vm, list);
    }
    pushChars(vm, s->chars + start, s->length - start);
    nox_append(vm, list);
    return 1;
}

static int stringRep(NoxVM *vm, int argc) {
    ObjString *s = noxLibCheckString(vm, 1);
    int times;
    if (s == NULL || !noxLibCheckInteger(vm, 2, &times)) {
        return 0;
    }
    times = times > 0 && s->length > 0 ? times : 0;
    TextBuffer text = noxTextStart(vm);
    if (noxTextRoom(&text, (uint64_t)s->length * (uint64_t)times)) {
        for (int i = 0; i < times; i++) {
            noxTextAppend(&text, s->chars, s->length);
        }
    }
    return noxLibPushText(&text);
}

static int stringStarts(NoxVM *vm, int argc) {
    ObjString *s = noxLibCheckString(vm, 1);
    ObjString *prefix = noxLibCheckString(vm, 2);
    if (s == NULL || prefix == NULL) {
        return 0;
    }
    nox_push_bool(vm, prefix->length <= s->length && memcmp(s->chars, prefix->chars, prefix->length) == 0);
    return 1;
}

static int stringEnds(NoxVM *vm, int argc) {
    ObjString *s = noxLibCheckString(vm, 1);
    ObjString *suffix = noxLibCheckString(vm, 2);
    if (s == NULL || suffix == NULL) {
        return 0;
    }
    nox_push_bool(vm, suffix->length <= s->length && memcmp(s->chars + s->length - suffix->length, suffix->chars, suffix->length) == 0);
    return 1;
}

// pad(s, width, fill) makes the string at least [width] bytes long with
// copies of [fill] (a space, if left out) in front of it, or after it for
// a negative width: the way a width works in "%(x:5)". Only whole copies
// of [fill] are added.
static int stringPad(NoxVM *vm, int argc) {
    (void)argc;
    nox_set_top(vm, 3);
    if (nox_is_nil(vm, 3)) {
        nox_pop(vm, 1);
        nox_push_string(vm, " ");
    }
    ObjString *s = noxLibCheckString(vm, 1);
    int width = nox_check_integer(vm, 2);
    ObjString *fill = noxLibCheckString(vm, 3);
    if (nox_has_error(vm)) {
        return 0;
    }
    if (fill->length == 0) {
        return nox_error_argument(vm, 3, "empty string");
    }
    bool after = width < 0;
    int missing = (after ? -width : width) - s->length;
    int copies = missing > 0 ? missing / fill->length : 0;
    TextBuffer text = noxTextStart(vm);
    if (noxTextRoom(&text, (uint64_t)s->length + (uint64_t)copies * (uint64_t)fill->length)) {
        if (after) {
            noxTextAppend(&text, s->chars, s->length);
        }
        for (int i = 0; i < copies; i++) {
            noxTextAppend(&text, fill->chars, fill->length);
        }
        if (!after) {
            noxTextAppend(&text, s->chars, s->length);
        }
    }
    return noxLibPushText(&text);
}

// replace(s, old, new): every `old` replaced by `new`.
static int stringReplace(NoxVM *vm, int argc) {
    ObjString *s = noxLibCheckString(vm, 1);
    ObjString *from = noxLibCheckString(vm, 2);
    ObjString *to = noxLibCheckString(vm, 3);
    if (s == NULL || from == NULL || to == NULL) {
        return 0;
    }
    if (from->length == 0) {
        return nox_error_argument(vm, 2, "empty string");
    }
    TextBuffer text = noxTextStart(vm);
    int start = 0;
    for (int at; (at = noxFindInString(s, from, start)) >= 0; start = at + from->length) {
        noxTextAppend(&text, s->chars + start, at - start);
        noxTextAppend(&text, to->chars, to->length);
    }
    noxTextAppend(&text, s->chars + start, s->length - start);
    return noxLibPushText(&text);
}

// byte(s, position): the byte value at a position (default 0), or nil.
static int stringByte(NoxVM *vm, int argc) {
    ObjString *s = noxLibCheckString(vm, 1);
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
    TextBuffer text = noxTextStart(vm);
    for (int i = 1; i <= argc; i++) {
        int byte = nox_check_integer(vm, i);
        if (byte < 0 || byte > 255) {
            nox_error_argument(vm, i, "value out of range");
        }
        char c = (char)byte;
        noxTextAppend(&text, &c, 1);
    }
    if (nox_has_error(vm)) {
        noxTextDrop(&text);
    }
    return noxLibPushText(&text);
}

static const NoxFunction stringFunctions[] = {
    {"find", stringFind, 2, 3},
    {"upper", stringUpper, 1, 1},
    {"lower", stringLower, 1, 1},
    {"trim", stringTrim, 1, 1},
    {"split", stringSplit, 2, 2},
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
