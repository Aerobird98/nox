/* The json module: values as JSON text and back, for saved games, settings
   and talking to other programs. Lists are arrays, maps are objects, nil is
   null. Values go in and out through the public API; only the text being
   built is memory of the VM's own, and numbers are read and written by
   number.h, which the public API has no way to: JSON writes "1.5" whatever
   C locale the application runs in. */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lib.h"
#include "number.h"

// How deep lists and maps may be nested, in either direction. It also ends
// the encoding of a list that holds itself.
#define JSON_MAX_DEPTH 128

// Text being built: the result of encode, or a string decode is reading.
typedef struct {
    NoxVM *vm;
    char *chars;
    size_t length;
    size_t capacity;
} Text;

static void freeText(Text *text) {
    FREE_ARRAY(text->vm, char, text->chars, text->capacity);
    text->chars = NULL;
    text->length = 0;
    text->capacity = 0;
}

// Adds [count] bytes. False, with an error raised, when there is no room.
static bool put(Text *text, const char *bytes, size_t count) {
    if (text->length + count + 1 > text->capacity) {
        size_t grown = text->capacity == 0 ? 256 : text->capacity;
        while (grown < text->length + count + 1) {
            grown *= 2;
        }
        if (grown > (size_t)NOX_MAX_STRING + 1) {
            nox_error_kind(text->vm, "overflow", "JSON text too long for a string");
            return false;
        }
        if (!noxLibRoom(text->vm, grown)) {
            return false;
        }
        text->chars = GROW_ARRAY(text->vm, char, text->chars, text->capacity, grown);
        text->capacity = grown;
    }
    memcpy(text->chars + text->length, bytes, count);
    text->length += count;
    return true;
}

static bool putString(Text *text, const char *chars) {
    return put(text, chars, strlen(chars));
}

/* Encoding */

// A line end and the spaces of [depth] levels, when the text is indented.
static bool putBreak(Text *text, int indent, int depth) {
    if (indent <= 0) {
        return true;
    }
    if (!put(text, "\n", 1)) {
        return false;
    }
    for (int i = 0; i < indent * depth; i++) {
        if (!put(text, " ", 1)) {
            return false;
        }
    }
    return true;
}

static bool putQuoted(Text *text, const char *chars, size_t length) {
    if (!put(text, "\"", 1)) {
        return false;
    }
    size_t start = 0;
    for (size_t i = 0; i < length; i++) {
        unsigned char c = (unsigned char)chars[i];
        const char *escape = NULL;
        char code[8];
        switch (c) {
            case '"':  escape = "\\\""; break;
            case '\\': escape = "\\\\"; break;
            case '\n': escape = "\\n"; break;
            case '\r': escape = "\\r"; break;
            case '\t': escape = "\\t"; break;
            default:
                if (c < 0x20) {
                    sprintf(code, "\\u%04x", c);
                    escape = code;
                }
                break;
        }
        if (escape != NULL) {
            if (!put(text, chars + start, i - start) || !putString(text, escape)) {
                return false;
            }
            start = i + 1;
        }
    }
    return put(text, chars + start, length - start) && put(text, "\"", 1);
}

// A number with as few digits as read back to the same number.
static bool putNumber(Text *text, double number) {
    char digits[40];
    if (number == floor(number) && fabs(number) < 1e15) {
        sprintf(digits, "%.0f", number == 0 ? 0.0 : number);  // No "-0".
    } else {
        for (int precision = 15; precision <= 17; precision++) {
            noxFormatDouble(digits, sizeof(digits), 'g', precision, number);
            if (noxStringToNumber(digits, NULL) == number) {
                break;
            }
        }
    }
    return putString(text, digits);
}

// Encodes the value on top of the stack, which stays there.
static bool encodeValue(Text *text, int indent, int depth) {
    NoxVM *vm = text->vm;
    NoxType type = nox_type(vm, -1);
    switch (type) {
        case NOX_TYPE_NIL: return putString(text, "null");
        case NOX_TYPE_BOOL: return putString(text, nox_to_bool(vm, -1) ? "true" : "false");
        case NOX_TYPE_NUMBER: {
            double number = nox_to_number(vm, -1);
            if (number != number || number - number != 0) {
                nox_error_kind(vm, "json", "Cannot encode %s: JSON has no such number", number != number ? "nan" : "inf");
                return false;
            }
            return putNumber(text, number);
        }
        case NOX_TYPE_STRING: {
            size_t length;
            const char *chars = nox_to_string(vm, -1, &length);
            return putQuoted(text, chars, length);
        }
        case NOX_TYPE_LIST:
        case NOX_TYPE_MAP: break;
        default:
            nox_error_kind(vm, "json", "Cannot encode a %s", nox_type_name(type));
            return false;
    }

    bool isMap = type == NOX_TYPE_MAP;
    if (depth >= JSON_MAX_DEPTH) {
        nox_error_kind(vm, "json", "Cannot encode what is nested deeper than %d (or holds itself)", JSON_MAX_DEPTH);
        return false;
    }
    if (!nox_check_stack(vm, 3)) {
        nox_error_kind(vm, "overflow", "Stack overflow");
        return false;
    }
    if (!put(text, isMap ? "{" : "[", 1)) {
        return false;
    }

    int count = 0;
    nox_push_nil(vm);
    while (nox_next(vm, -2)) {
        // The container, the key and the value.
        if (count++ > 0 && !put(text, ",", 1)) {
            return false;
        }
        if (!putBreak(text, indent, depth + 1)) {
            return false;
        }
        if (isMap) {
            size_t length;
            const char *key = nox_to_string(vm, -2, &length);
            if (key == NULL) {
                nox_error_kind(vm, "json", "Cannot encode a map with a %s for a key: the keys of JSON are strings", nox_type_name(nox_type(vm, -2)));
                return false;
            }
            if (!putQuoted(text, key, length) || !put(text, ": ", indent > 0 ? 2 : 1)) {
                return false;
            }
        }
        if (!encodeValue(text, indent, depth + 1)) {
            return false;
        }
        nox_pop(vm, 1);
    }
    if (count > 0 && !putBreak(text, indent, depth)) {
        return false;
    }
    return put(text, isMap ? "}" : "]", 1);
}

// encode(value, indent) is the value as JSON text: on one line, or with
// each item on a line of its own behind [indent] spaces a level.
int noxLibJsonEncode(NoxVM *vm, int argc) {
    int indent = nox_opt_integer(vm, 2, 0);
    if (nox_has_error(vm)) {
        return 0;
    }
    if (indent < 0 || indent > 16) {
        return nox_error_kind(vm, "argument", "Bad argument #2 to 'json.encode' (an indent of 0 to 16 expected)");
    }

    Text text;
    text.vm = vm;
    text.chars = NULL;
    text.length = 0;
    text.capacity = 0;

    nox_push_value(vm, 1);
    if (!encodeValue(&text, indent, 0)) {
        freeText(&text);
        return 0;
    }
    (void)argc;
    // The text was given room for its end.
    text.chars = GROW_ARRAY(vm, char, text.chars, text.capacity, text.length + 1);
    text.chars[text.length] = '\0';
    noxLibPushValue(vm, OBJ_VAL(noxTakeString(vm, text.chars, (int)text.length)));
    return 1;
}

/* Decoding */

typedef struct {
    NoxVM *vm;
    const char *chars;
    size_t length;
    size_t at;
    Text scratch;  // A string with escapes, while it is read.
} Reader;

static bool fail(Reader *reader, const char *message) {
    nox_error_kind(reader->vm, "json", "Not JSON at byte %d: %s", (int)reader->at, message);
    return false;
}

static void skipSpace(Reader *reader) {
    while (reader->at < reader->length) {
        char c = reader->chars[reader->at];
        if (c != ' ' && c != '\n' && c != '\r' && c != '\t') {
            break;
        }
        reader->at++;
    }
}

// The four hex digits at [at] as a number, or -1.
static int readHex(Reader *reader, size_t at) {
    if (reader->length - at < 4) {
        return -1;
    }
    int value = 0;
    for (int i = 0; i < 4; i++) {
        char c = reader->chars[at + (size_t)i];
        int digit = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (digit < 0) {
            return -1;
        }
        value = value * 16 + digit;
    }
    return value;
}

// Reads the string that starts at the quote under the reader and pushes it.
static bool readString(Reader *reader) {
    const char *chars = reader->chars;
    size_t start = ++reader->at;

    // Most strings have nothing to undo: they are copied as they stand.
    size_t at = start;
    while (at < reader->length && chars[at] != '"' && chars[at] != '\\' && (unsigned char)chars[at] >= 0x20) {
        at++;
    }
    if (at < reader->length && chars[at] == '"') {
        nox_push_lstring(reader->vm, chars + start, at - start);
        reader->at = at + 1;
        return true;
    }

    Text *scratch = &reader->scratch;
    scratch->length = 0;
    if (!put(scratch, chars + start, at - start)) {
        return false;
    }
    reader->at = at;
    for (;;) {
        if (reader->at >= reader->length) {
            return fail(reader, "the string does not end");
        }
        unsigned char c = (unsigned char)chars[reader->at];
        if (c == '"') {
            reader->at++;
            break;
        }
        if (c < 0x20) {
            return fail(reader, "a control character in a string");
        }
        if (c != '\\') {
            if (!put(scratch, chars + reader->at, 1)) {
                return false;
            }
            reader->at++;
            continue;
        }

        if (reader->at + 1 >= reader->length) {
            return fail(reader, "the string does not end");
        }
        char escape = chars[reader->at + 1];
        char plain = '\0';
        switch (escape) {
            case '"':  plain = '"'; break;
            case '\\': plain = '\\'; break;
            case '/':  plain = '/'; break;
            case 'b':  plain = '\b'; break;
            case 'f':  plain = '\f'; break;
            case 'n':  plain = '\n'; break;
            case 'r':  plain = '\r'; break;
            case 't':  plain = '\t'; break;
            case 'u':  break;
            default:   return fail(reader, "an escape JSON does not have");
        }
        if (escape != 'u') {
            if (!put(scratch, &plain, 1)) {
                return false;
            }
            reader->at += 2;
            continue;
        }

        int code = readHex(reader, reader->at + 2);
        if (code < 0) {
            return fail(reader, "\\u takes four hex digits");
        }
        size_t next = reader->at + 6;
        if (code >= 0xDC00 && code <= 0xDFFF) {
            return fail(reader, "the second half of a character without its first");
        }
        if (code >= 0xD800 && code <= 0xDBFF) {
            // A character past U+FFFF is written as two halves.
            int low = next + 1 < reader->length && chars[next] == '\\' && chars[next + 1] == 'u' ? readHex(reader, next + 2) : -1;
            if (low < 0xDC00 || low > 0xDFFF) {
                return fail(reader, "the first half of a character without its second");
            }
            code = 0x10000 + ((code - 0xD800) << 10) + (low - 0xDC00);
            next += 6;
        }

        char bytes[4];
        size_t count;
        if (code < 0x80) {
            bytes[0] = (char)code;
            count = 1;
        } else if (code < 0x800) {
            bytes[0] = (char)(0xC0 | (code >> 6));
            bytes[1] = (char)(0x80 | (code & 0x3F));
            count = 2;
        } else if (code < 0x10000) {
            bytes[0] = (char)(0xE0 | (code >> 12));
            bytes[1] = (char)(0x80 | ((code >> 6) & 0x3F));
            bytes[2] = (char)(0x80 | (code & 0x3F));
            count = 3;
        } else {
            bytes[0] = (char)(0xF0 | (code >> 18));
            bytes[1] = (char)(0x80 | ((code >> 12) & 0x3F));
            bytes[2] = (char)(0x80 | ((code >> 6) & 0x3F));
            bytes[3] = (char)(0x80 | (code & 0x3F));
            count = 4;
        }
        if (!put(scratch, bytes, count)) {
            return false;
        }
        reader->at = next;
    }

    nox_push_lstring(reader->vm, scratch->chars, scratch->length);
    return true;
}

static bool jsonDigit(char c) {
    return c >= '0' && c <= '9';
}

// Reads a number and pushes it. JSON is stricter than strtod: no hex, no
// leading zeros or plus, digits on both sides of the point.
static bool readNumber(Reader *reader) {
    const char *chars = reader->chars;  // Ends with a zero byte, so reading one past is safe.
    size_t at = reader->at;
    if (chars[at] == '-') {
        at++;
    }
    if (chars[at] == '0') {
        at++;
    } else if (jsonDigit(chars[at])) {
        while (jsonDigit(chars[at])) {
            at++;
        }
    } else {
        return fail(reader, "a value expected");
    }
    if (chars[at] == '.') {
        at++;
        if (!jsonDigit(chars[at])) {
            reader->at = at;
            return fail(reader, "digits expected after the point");
        }
        while (jsonDigit(chars[at])) {
            at++;
        }
    }
    if (chars[at] == 'e' || chars[at] == 'E') {
        at++;
        if (chars[at] == '+' || chars[at] == '-') {
            at++;
        }
        if (!jsonDigit(chars[at])) {
            reader->at = at;
            return fail(reader, "digits expected in the exponent");
        }
        while (jsonDigit(chars[at])) {
            at++;
        }
    }

    double number = noxStringToNumber(chars + reader->at, NULL);
    if (number - number != 0) {
        return fail(reader, "the number is too large");
    }
    nox_push_number(reader->vm, number);
    reader->at = at;
    return true;
}

static bool readWord(Reader *reader, const char *word) {
    size_t length = strlen(word);
    if (reader->length - reader->at < length || memcmp(reader->chars + reader->at, word, length) != 0) {
        return fail(reader, "a value expected");
    }
    reader->at += length;
    return true;
}

// Reads the value under the reader and pushes it.
static bool readValue(Reader *reader, int depth) {
    NoxVM *vm = reader->vm;
    skipSpace(reader);
    if (reader->at >= reader->length) {
        return fail(reader, "a value expected");
    }

    char c = reader->chars[reader->at];
    switch (c) {
        case '"': return readString(reader);
        case 't':
            if (!readWord(reader, "true")) {
                return false;
            }
            nox_push_bool(vm, true);
            return true;
        case 'f':
            if (!readWord(reader, "false")) {
                return false;
            }
            nox_push_bool(vm, false);
            return true;
        case 'n':
            if (!readWord(reader, "null")) {
                return false;
            }
            nox_push_nil(vm);
            return true;
        case '[':
        case '{': break;
        default: return readNumber(reader);
    }

    bool isMap = c == '{';
    if (depth >= JSON_MAX_DEPTH) {
        return fail(reader, "nested too deep");
    }
    if (!nox_check_stack(vm, 3)) {
        nox_error_kind(vm, "overflow", "Stack overflow");
        return false;
    }
    if (isMap) {
        nox_new_map(vm);
    } else {
        nox_new_list(vm);
    }
    reader->at++;
    skipSpace(reader);
    if (reader->at < reader->length && reader->chars[reader->at] == (isMap ? '}' : ']')) {
        reader->at++;
        return true;
    }

    for (;;) {
        if (isMap) {
            skipSpace(reader);
            if (reader->at >= reader->length || reader->chars[reader->at] != '"') {
                return fail(reader, "a key in quotes expected");
            }
            if (!readString(reader)) {
                return false;
            }
            skipSpace(reader);
            if (reader->at >= reader->length || reader->chars[reader->at] != ':') {
                return fail(reader, "':' expected after the key");
            }
            reader->at++;
        }
        if (!readValue(reader, depth + 1)) {
            return false;
        }
        // A key that is null is a key the map does not have.
        if (!(isMap ? nox_set_index(vm, -3) : nox_append(vm, -2))) {
            if (!nox_has_error(vm)) {
                nox_error_kind(vm, "memory", "Out of memory");
            }
            return false;
        }

        skipSpace(reader);
        char next = reader->at < reader->length ? reader->chars[reader->at] : '\0';
        if (next == ',') {
            reader->at++;
        } else if (next == (isMap ? '}' : ']')) {
            reader->at++;
            return true;
        } else {
            return fail(reader, isMap ? "',' or '}' expected" : "',' or ']' expected");
        }
    }
}

// decode(text) is the value the JSON text describes.
int noxLibJsonDecode(NoxVM *vm, int argc) {
    (void)argc;
    Reader reader;
    reader.vm = vm;
    reader.chars = nox_check_string(vm, 1, &reader.length);
    if (reader.chars == NULL) {
        return 0;
    }
    reader.at = 0;
    reader.scratch.vm = vm;
    reader.scratch.chars = NULL;
    reader.scratch.length = 0;
    reader.scratch.capacity = 0;

    bool read = readValue(&reader, 0);
    if (read) {
        skipSpace(&reader);
        if (reader.at < reader.length) {
            read = fail(&reader, "text after the value");
        }
    }
    freeText(&reader.scratch);
    return read ? 1 : 0;
}

static const NoxFunction jsonFunctions[] = {
    {"encode", noxLibJsonEncode, 1, 2},
    {"decode", noxLibJsonDecode, 1, 1},
    {NULL, NULL, 0, 0},
};

void nox_open_json(NoxVM *vm) {
    nox_new_library(vm, "json", jsonFunctions);
    nox_register_module(vm, "json");
}
