/* The utf8 module: strings as text. A Nox string is bytes, and its length,
   its indexes and its slices count bytes; these functions count characters
   (code points) in strings that hold UTF-8. Written on the public API
   alone, like a module an application adds. */

#include <stdbool.h>
#include <stdint.h>

#include "nox.h"

// Decodes the character at [at], which is before [length]. Returns how
// many bytes it takes, or 0 if what is there is not UTF-8: a wrong byte, a
// character cut short, one written longer than it needs to be, half of a
// surrogate pair or a number past the last character there is.
static int decode(const unsigned char *bytes, size_t length, size_t at, uint32_t *code) {
    unsigned char first = bytes[at];
    int count;
    uint32_t value;
    uint32_t least;
    if (first < 0x80) {
        *code = first;
        return 1;
    } else if (first >= 0xC2 && first <= 0xDF) {
        count = 2, value = first & 0x1F, least = 0x80;
    } else if (first >= 0xE0 && first <= 0xEF) {
        count = 3, value = first & 0x0F, least = 0x800;
    } else if (first >= 0xF0 && first <= 0xF4) {
        count = 4, value = first & 0x07, least = 0x10000;
    } else {
        return 0;
    }
    if (length - at < (size_t)count) {
        return 0;
    }
    for (int i = 1; i < count; i++) {
        unsigned char next = bytes[at + (size_t)i];
        if ((next & 0xC0) != 0x80) {
            return 0;
        }
        value = (value << 6) | (next & 0x3F);
    }
    if (value < least || value > 0x10FFFF || (value >= 0xD800 && value <= 0xDFFF)) {
        return 0;
    }
    *code = value;
    return count;
}

// Writes [code] as UTF-8 into [bytes] (room for 4) and returns the count.
static int encode(uint32_t code, char *bytes) {
    if (code < 0x80) {
        bytes[0] = (char)code;
        return 1;
    }
    if (code < 0x800) {
        bytes[0] = (char)(0xC0 | (code >> 6));
        bytes[1] = (char)(0x80 | (code & 0x3F));
        return 2;
    }
    if (code < 0x10000) {
        bytes[0] = (char)(0xE0 | (code >> 12));
        bytes[1] = (char)(0x80 | ((code >> 6) & 0x3F));
        bytes[2] = (char)(0x80 | (code & 0x3F));
        return 3;
    }
    bytes[0] = (char)(0xF0 | (code >> 18));
    bytes[1] = (char)(0x80 | ((code >> 12) & 0x3F));
    bytes[2] = (char)(0x80 | ((code >> 6) & 0x3F));
    bytes[3] = (char)(0x80 | (code & 0x3F));
    return 4;
}

static int invalid(NoxVM *vm, size_t at) {
    return nox_error_kind(vm, "value", "Not UTF-8 at byte %d", (int)at);
}

// The characters of the string in argument 1: how many there are, or -1
// with an error reported.
static int countCharacters(NoxVM *vm, const unsigned char **bytes, size_t *length) {
    *bytes = (const unsigned char *)nox_check_string(vm, 1, length);
    if (*bytes == NULL) {
        return -1;
    }
    int count = 0;
    for (size_t at = 0; at < *length; count++) {
        uint32_t code;
        int size = decode(*bytes, *length, at, &code);
        if (size == 0) {
            invalid(vm, at);
            return -1;
        }
        at += (size_t)size;
    }
    return count;
}

// valid(s): whether the string is UTF-8 from end to end.
static int utf8Valid(NoxVM *vm, int argc) {
    (void)argc;
    size_t length = 0;
    const unsigned char *bytes = (const unsigned char *)nox_check_string(vm, 1, &length);
    if (bytes == NULL) {
        return 0;
    }
    bool valid = true;
    for (size_t at = 0; at < length && valid;) {
        uint32_t code;
        int size = decode(bytes, length, at, &code);
        valid = size != 0;
        at += (size_t)size;
    }
    nox_push_bool(vm, valid);
    return 1;
}

// len(s): how many characters the string has.
static int utf8Len(NoxVM *vm, int argc) {
    (void)argc;
    const unsigned char *bytes;
    size_t length;
    int count = countCharacters(vm, &bytes, &length);
    if (count < 0) {
        return 0;
    }
    nox_push_number(vm, count);
    return 1;
}

// chars(s) is a list of the characters, each a string; codes(s) a list of
// their numbers.
static int pushEach(NoxVM *vm, bool asNumbers) {
    size_t length = 0;
    const unsigned char *bytes = (const unsigned char *)nox_check_string(vm, 1, &length);
    if (bytes == NULL) {
        return 0;
    }
    nox_new_list(vm);
    for (size_t at = 0; at < length;) {
        uint32_t code;
        int size = decode(bytes, length, at, &code);
        if (size == 0) {
            return invalid(vm, at);
        }
        if (asNumbers) {
            nox_push_number(vm, code);
        } else {
            nox_push_lstring(vm, (const char *)bytes + at, (size_t)size);
        }
        if (!nox_append(vm, -2)) {
            return nox_error_kind(vm, "memory", "Out of memory");
        }
        at += (size_t)size;
    }
    return 1;
}

static int utf8Chars(NoxVM *vm, int argc) {
    (void)argc;
    return pushEach(vm, false);
}

static int utf8Codes(NoxVM *vm, int argc) {
    (void)argc;
    return pushEach(vm, true);
}

// char(code, ...) is the string of the characters with those numbers.
static int utf8Char(NoxVM *vm, int argc) {
    char small[64];
    char *bytes = small;
    if (argc > (int)sizeof(small) / 4) {
        // A userdata is memory the collector takes back by itself.
        bytes = (char *)nox_new_userdata(vm, (size_t)argc * 4, "utf8.buffer", NULL);
    }
    size_t length = 0;
    for (int i = 1; i <= argc; i++) {
        double code = nox_check_number(vm, i);
        if (nox_has_error(vm)) {
            return 0;
        }
        if (!(code >= 0 && code <= 0x10FFFF) || code != (double)(uint32_t)code || (code >= 0xD800 && code <= 0xDFFF)) {
            return nox_error_kind(vm, "value", "Argument %d is not the number of a character", i);
        }
        length += (size_t)encode((uint32_t)code, bytes + length);
    }
    nox_push_lstring(vm, bytes, length);
    return 1;
}

// sub(s, start, end) is the part of the string from character [start] up
// to but not including character [end] (the end of the string if left
// out). Positions count from 0, negative ones from the end, and are
// brought into the string, as in a slice.
static int utf8Sub(NoxVM *vm, int argc) {
    (void)argc;
    const unsigned char *bytes;
    size_t length;
    int count = countCharacters(vm, &bytes, &length);
    if (count < 0) {
        return 0;
    }
    int start = nox_check_integer(vm, 2);
    int end = nox_opt_integer(vm, 3, count);
    if (nox_has_error(vm)) {
        return 0;
    }
    start = start < 0 ? start + count : start;
    end = end < 0 ? end + count : end;
    start = start < 0 ? 0 : start > count ? count : start;
    end = end < start ? start : end > count ? count : end;

    size_t from = 0;
    size_t to = 0;
    int index = 0;
    for (size_t at = 0; index <= end; index++) {
        if (index == start) {
            from = at;
        }
        if (index == end) {
            to = at;
            break;
        }
        uint32_t code;
        at += (size_t)decode(bytes, length, at, &code);
    }
    nox_push_lstring(vm, (const char *)bytes + from, to - from);
    return 1;
}

static const NoxFunction utf8Functions[] = {
    {"valid", utf8Valid, 1, 1}, {"len", utf8Len, 1, 1}, {"chars", utf8Chars, 1, 1}, {"codes", utf8Codes, 1, 1}, {"char", utf8Char, 0, -1}, {"sub", utf8Sub, 2, 3}, {NULL, NULL, 0, 0},
};

void nox_open_utf8(NoxVM *vm) {
    nox_new_library(vm, "utf8", utf8Functions);
    nox_register_module(vm, "utf8");
}
