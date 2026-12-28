#include "object.h"

#include <limits.h>
#include <math.h>
#include <string.h>

#include "memory.h"
#include "number.h"
#include "stringset.h"
#include "vm.h"

Obj *noxAllocateObject(VM *vm, size_t size, ObjType type) {
    Obj *object = (Obj *)noxReallocate(vm, NULL, 0, size);
    object->type = (uint8_t)type;
    object->mark = vm->gcWhite;
    object->size = (uint32_t)(size < 0xffffffffu ? size : 0xffffffffu);
    object->next = vm->objects;
    vm->objects = object;

#ifdef DEBUG_TRACE_MEMORY
    printf("Allocate %ld %p %d.\n", (long int)size, (void *)object, object->type);
#endif

    return object;
}

#define ALLOCATE_OBJ(vm, type, objType) (type *)noxAllocateObject(vm, sizeof(type), objType)

/* Kinds of values */

// In the order of NoxType, and of MapKind after that.
static const char *const kinds[] = {"nil",     "a bool", "a number", "a string", "a function", "a userdata", "a list",
                                    "a map",   "a fiber", "a range", "an error", "a class",    "an object",  "a module"};
#define KIND_COUNT ((int)(sizeof(kinds) / sizeof(kinds[0])))

int noxKindOf(Value value) {
    if (IS_NUMBER(value)) {
        return NOX_TYPE_NUMBER;
    }
    if (IS_BOOL(value)) {
        return NOX_TYPE_BOOL;
    }
    if (!IS_OBJ(value)) {
        return NOX_TYPE_NIL;  // Or the slot of a global that is not defined yet.
    }
    switch (OBJ_TYPE(value)) {
        case OBJ_STRING:   return NOX_TYPE_STRING;
        case OBJ_USERDATA: return NOX_TYPE_USERDATA;
        case OBJ_LIST:     return NOX_TYPE_LIST;
        case OBJ_MAP:      return AS_MAP(value)->kind == MAP_PLAIN ? NOX_TYPE_MAP : NOX_TYPE_ERROR + AS_MAP(value)->kind;
        case OBJ_FIBER:    return NOX_TYPE_FIBER;
        case OBJ_RANGE:    return NOX_TYPE_RANGE;
        case OBJ_ERROR:    return NOX_TYPE_ERROR;
        default:           return NOX_TYPE_FUNCTION;
    }
}

const char *noxDescribeType(Value value) {
    return kinds[noxKindOf(value)];
}

const char *noxNameOfKind(int kind) {
    const char *article = strchr(kinds[kind], ' ');
    return article == NULL ? kinds[kind] : article + 1;
}

int noxFindKind(const char *name, int length) {
    for (int kind = 0; kind < KIND_COUNT; kind++) {
        if (strlen(noxNameOfKind(kind)) == (size_t)length && memcmp(noxNameOfKind(kind), name, (size_t)length) == 0) {
            return kind;
        }
    }
    return -1;
}

/* Strings */

// Whether the string's bytes live in the object itself (short strings): its
// allocation is larger than the object. Not whether they come right after
// it, which a buffer of its own may happen to do as well, from the same
// pool.
#define IS_INLINE_STRING(string) ((string)->obj.size > sizeof(ObjString))

// A long string, which takes over [chars]. It is not interned and is hashed
// on demand.
static ObjString *allocateString(VM *vm, char *chars, int length) {
    ObjString *string = ALLOCATE_OBJ(vm, ObjString, OBJ_STRING);
    string->length = length;
    string->chars = chars;
    string->hash = 0;
    string->hashed = false;
    string->isPrivate = length > 0 && chars[0] == '_';
    string->capacity = length + 1;
    string->owner = NULL;
    string->exposed = false;
    string->interned = false;
    return string;
}

// A short string, not interned: a copy of [chars] stored right after the
// object, in the same allocation.
static ObjString *allocateShortString(VM *vm, const char *chars, int length) {
    size_t size = sizeof(ObjString) + (size_t)length + 1;
    ObjString *string = (ObjString *)noxAllocateObject(vm, size, OBJ_STRING);
    string->length = length;
    string->chars = (char *)(string + 1);
    memcpy(string->chars, chars, (size_t)length);
    string->chars[length] = '\0';
    string->hash = 0;
    string->hashed = false;
    string->isPrivate = length > 0 && chars[0] == '_';
    string->capacity = 0;  // The bytes are not a buffer of their own.
    string->owner = NULL;
    string->exposed = false;
    string->interned = false;
    return string;
}

// Puts a short string that has no interned equal into the set.
static void intern(VM *vm, ObjString *string, uint32_t hash) {
    string->hash = hash;
    string->hashed = true;
    string->interned = true;

    noxPush(vm, OBJ_VAL(string));
    noxStringSetAdd(vm, &vm->strings, string);
    noxPop(vm);
}

// Hashes eight bytes per step. The value only
// has to be consistent within one process (it is never stored), so the
// byte order of the machine doesn't matter.
uint32_t noxHashChars(const char *key, int length) {
    uint64_t hash = 0x9e3779b97f4a7c15ULL ^ (uint64_t)length;
    int i = 0;
    for (; i + 8 <= length; i += 8) {
        uint64_t word;
        memcpy(&word, key + i, 8);
        hash = (hash ^ word) * 0xff51afd7ed558ccdULL;
        hash ^= hash >> 32;
    }

    uint64_t tail = 0;
    for (int shift = 0; i < length; i++, shift += 8) {
        tail |= (uint64_t)(uint8_t)key[i] << shift;
    }
    hash = (hash ^ tail) * 0xc4ceb9fe1a85ec53ULL;
    hash ^= hash >> 29;
    hash *= 0xff51afd7ed558ccdULL;
    hash ^= hash >> 32;
    return (uint32_t)hash;
}

ObjString *noxTakeString(VM *vm, char *chars, int length) {
    if (length > NOX_SHORT_STRING) {
        return allocateString(vm, chars, length);
    }

    // A short string keeps its bytes in the object: copy them and let the
    // buffer go.
    ObjString *string = allocateShortString(vm, chars, length);
    FREE_ARRAY(vm, char, chars, length + 1);
    return string;
}

ObjString *noxNewString(VM *vm, const char *chars, int length) {
    if (chars == NULL) {
        chars = "";  // An empty buffer; the library calls below need a pointer.
    }
    if (length <= NOX_SHORT_STRING) {
        return allocateShortString(vm, chars, length);
    }

    char *heapChars = ALLOCATE_ARRAY(vm, char, length + 1);
    memcpy(heapChars, chars, (size_t)length);
    heapChars[length] = '\0';

    return allocateString(vm, heapChars, length);
}

// The string of these bytes that is interned already, or NULL.
static ObjString *findInterned(VM *vm, const char *chars, int length, uint32_t hash) {
    ObjString *string = noxStringSetFind(&vm->strings, chars, length, hash);
    if (string != NULL) {
        noxResurrect(vm, (Obj *)string);
    }
    return string;
}

ObjString *noxCopyString(VM *vm, const char *chars, int length) {
    if (length > NOX_SHORT_STRING) {
        return noxNewString(vm, chars, length);
    }
    if (chars == NULL) {
        chars = "";
    }

    uint32_t hash = noxHashChars(chars, length);
    ObjString *string = findInterned(vm, chars, length, hash);
    if (string == NULL) {
        string = allocateShortString(vm, chars, length);
        intern(vm, string, hash);
    }
    return string;
}

ObjString *noxInternString(VM *vm, ObjString *string) {
    if (string->interned || string->length > NOX_SHORT_STRING) {
        return string;
    }

    uint32_t hash = noxStringHash(string);
    ObjString *interned = findInterned(vm, string->chars, string->length, hash);
    if (interned == NULL) {
        intern(vm, string, hash);
        return string;
    }
    return interned;
}

static int formatNumber(char *out, size_t size, double number);

// Copies the text of a string or a number into [out] if it fits in [room]
// bytes; returns its length, or -1 if it is something else or too long.
static int shortText(Value value, char *out, int room) {
    if (IS_STRING(value)) {
        ObjString *string = AS_STRING(value);
        if (string->length > room) {
            return -1;
        }
        memcpy(out, string->chars, (size_t)string->length);
        return string->length;
    }
    if (IS_NUMBER(value)) {
        char number[32];
        int length = formatNumber(number, sizeof(number), AS_NUMBER(value));
        if (length > room) {
            return -1;
        }
        memcpy(out, number, (size_t)length);
        return length;
    }
    return -1;
}

// The common small concatenation ("k" .. i, a .. b): strings and numbers
// that together make a short string. It is built on the C stack, with no
// intermediate strings. NULL if this is not such a case.
//
// This is how programs build the keys they look up, often the same few
// again and again. So if the content is interned already, the result is
// that string and nothing is allocated; otherwise it is a new string that
// is not interned, which costs the set nothing. Either way the hash is
// known from here on.
ObjString *noxConcatShort(VM *vm, Value a, Value b) {
    char chars[NOX_SHORT_STRING];
    int left = shortText(a, chars, NOX_SHORT_STRING);
    if (left < 0) {
        return NULL;
    }
    int right = shortText(b, chars + left, NOX_SHORT_STRING - left);
    if (right < 0) {
        return NULL;
    }

    int length = left + right;
    uint32_t hash = noxHashChars(chars, length);
    ObjString *string = findInterned(vm, chars, length, hash);
    if (string == NULL) {
        string = allocateShortString(vm, chars, length);
        string->hash = hash;
        string->hashed = true;
    }
    return string;
}

bool noxObjectsEqual(Obj *a, Obj *b) {
    if (a->type != b->type) {
        return false;
    }
    if (a->type == OBJ_STRING) {
        return noxStringsEqual((ObjString *)a, (ObjString *)b);
    }
    if (a->type == OBJ_RANGE) {
        // A range cannot change, so like a string it is its contents.
        ObjRange *x = (ObjRange *)a;
        ObjRange *y = (ObjRange *)b;
        return x->start == y->start && x->end == y->end && x->step == y->step;
    }
    return false;
}

// Negative, zero or positive as [a] sorts before, with or after [b], byte by
// byte.
int noxCompareStrings(ObjString *a, ObjString *b) {
    int shorter = a->length < b->length ? a->length : b->length;
    int order = memcmp(a->chars, b->chars, (size_t)shorter);
    return order != 0 ? order : a->length - b->length;
}

int noxFindInString(const ObjString *whole, const ObjString *part, int start) {
    if (part->length == 0) {
        return start <= whole->length ? start : -1;
    }
    // From one occurrence of its first byte to the next.
    for (int left = whole->length - part->length - start; left >= 0; left = whole->length - part->length - start) {
        const char *found = (const char *)memchr(whole->chars + start, part->chars[0], (size_t)left + 1);
        if (found == NULL) {
            return -1;
        }
        start = (int)(found - whole->chars);
        if (part->length == 1 || memcmp(found, part->chars, (size_t)part->length) == 0) {
            return start;
        }
        start++;
    }
    return -1;
}

// The bytes noxConcatStrings allocates for [a] followed by [b].
size_t noxConcatSize(ObjString *a, ObjString *b) {
    size_t length = (size_t)a->length + (size_t)b->length;
    if (a->length <= NOX_SHORT_STRING) {
        return length + 1;
    }
    if (a->owner == NULL && !a->exposed && (size_t)a->capacity > length) {
        return 0;  // Appended in place.
    }
    return length + length / 2 + 16;
}

// [a] followed by [b]. Both must be reachable (on the stack, say): this
// allocates.
ObjString *noxConcatStrings(VM *vm, ObjString *a, ObjString *b) {
    int length = a->length + b->length;

    // Anything onto a short string, which is rarely the start of a long
    // build-up, is made in one piece.
    if (a->length <= NOX_SHORT_STRING) {
        char *chars = ALLOCATE_ARRAY(vm, char, length + 1);
        memcpy(chars, a->chars, a->length);
        memcpy(chars + a->length, b->chars, b->length);
        chars[length] = '\0';
        return noxTakeString(vm, chars, length);
    }

    ObjString *result = ALLOCATE_OBJ(vm, ObjString, OBJ_STRING);
    result->length = 0;
    result->chars = NULL;
    result->hash = 0;
    result->hashed = false;
    result->isPrivate = a->length > 0 ? a->isPrivate : b->isPrivate;
    result->capacity = 0;
    result->owner = NULL;
    result->exposed = false;
    result->interned = false;

    if (a->owner == NULL && !a->exposed && a->capacity > length) {
        // Room to spare after [a]: append in place and take the buffer over.
        // ([b] may be a view of the same buffer; its bytes come before.)
        memcpy(a->chars + a->length, b->chars, b->length);
        a->chars[length] = '\0';
        result->chars = a->chars;
        result->capacity = a->capacity;
        a->capacity = 0;
        a->owner = result;
        noxBarrierObject(vm, result);
    } else {
        // A new buffer with room for more: strings built piece by piece
        // then cost one copy per doubling, not one per piece.
        noxPush(vm, OBJ_VAL(result));
        int capacity = length + length / 2 + 16;
        char *chars = ALLOCATE_ARRAY(vm, char, capacity);
        noxPop(vm);
        memcpy(chars, a->chars, a->length);
        memcpy(chars + a->length, b->chars, b->length);
        chars[length] = '\0';
        result->chars = chars;
        result->capacity = capacity;
    }

    result->length = length;
    return result;
}

// The string's bytes followed by a NUL, for C code. A view gets its own
// buffer first, and the string is never appended to in place afterwards, so
// the NUL stays put for as long as the string lives. This never starts a
// collection.
const char *noxCString(VM *vm, ObjString *string) {
    string->exposed = true;
    if (string->owner != NULL) {
        // Freed through noxReallocate later, so not of a pooled size.
        size_t size = RAW_SIZE((size_t)string->length + 1);
        char *chars = (char *)noxRawReallocate(vm, NULL, size);
        vm->bytesAllocated += size;
        memcpy(chars, string->chars, (size_t)string->length);
        chars[string->length] = '\0';
        string->chars = chars;
        string->capacity = (int)size;
        string->owner = NULL;
    }
    return string->chars;
}

/* Text built piece by piece */

TextBuffer noxTextStart(VM *vm) {
    TextBuffer text = {vm, NULL, 0, 0, false, false};
    return text;
}

void noxTextDrop(TextBuffer *text) {
    FREE_ARRAY(text->vm, char, text->chars, text->capacity);
    text->chars = NULL;
    text->length = 0;
    text->capacity = 0;
    text->failed = true;
}

bool noxTextRoom(TextBuffer *text, uint64_t count) {
    uint64_t needed = (uint64_t)text->length + count + 1;  // A string ends with a zero byte.
    if (text->failed || needed <= (uint64_t)text->capacity) {
        return !text->failed;
    }

    // At least twice as much as before, so that many small pieces are not
    // copied over and over.
    const uint64_t most = (uint64_t)NOX_MAX_STRING + 1;
    uint64_t capacity = text->capacity < 32 ? 64 : (uint64_t)text->capacity * 2;
    capacity = capacity < needed ? needed : capacity > most ? most : capacity;
    text->tooLong = needed > most;
    char *grown = NULL;
    if (!text->tooLong && noxCanAllocate(text->vm, (size_t)capacity)) {
        grown = (char *)noxTryReallocate(text->vm, text->chars, (size_t)text->capacity, (size_t)capacity);
    }
    if (grown == NULL) {
        noxTextDrop(text);
        return false;
    }
    text->chars = grown;
    text->capacity = (int)capacity;
    return true;
}

ObjString *noxTextEnd(TextBuffer *text) {
    if (text->failed) {
        return NULL;
    }
    if (text->length <= NOX_SHORT_STRING) {
        // A short string keeps its bytes in the object.
        ObjString *string = noxNewString(text->vm, text->chars, text->length);
        noxTextDrop(text);
        return string;
    }
    char *chars = GROW_ARRAY(text->vm, char, text->chars, text->capacity, text->length + 1);
    chars[text->length] = '\0';
    return allocateString(text->vm, chars, text->length);
}

bool noxTextPush(TextBuffer *text) {
    ObjString *string = noxTextEnd(text);
    if (string != NULL) {
        noxPush(text->vm, OBJ_VAL(string));
    }
    return string != NULL;
}

void noxTextFormat(TextBuffer *text, const char *format, ...) {
    va_list args;
    va_start(args, format);
    int length = vsnprintf(NULL, 0, format, args);
    va_end(args);
    if (length > 0 && noxTextRoom(text, (uint64_t)length)) {
        va_start(args, format);
        vsnprintf(text->chars + text->length, (size_t)length + 1, format, args);
        va_end(args);
        text->length += length;
    }
}

void noxTextQuote(TextBuffer *text, const char *chars, int length, bool json) {
    noxTextPut(text, "\"");
    int start = 0;  // Of the plain bytes, which go in one piece.
    for (int i = 0; i < length; i++) {
        unsigned char c = (unsigned char)chars[i];
        char escape[8] = {'\\', 0};
        switch (c) {
            case '"':
            case '\\': escape[1] = (char)c; break;
            case '\n': escape[1] = 'n'; break;
            case '\r': escape[1] = 'r'; break;
            case '\t': escape[1] = 't'; break;
            default:
                if (c == '%' && !json && i + 1 < length && chars[i + 1] == '(') {
                    escape[1] = '%';  // It would start an interpolation.
                } else if (c == '\0' && !json) {
                    escape[1] = '0';
                } else if (c < 0x20 || (c == 0x7f && !json)) {
                    snprintf(escape, sizeof(escape), json ? "\\u%04x" : "\\x%02x", c);
                } else {
                    continue;
                }
                break;
        }
        noxTextAppend(text, chars + start, i - start);
        noxTextPut(text, escape);
        start = i + 1;
    }
    noxTextAppend(text, chars + start, length - start);
    noxTextPut(text, "\"");
}

/* Stringify */

typedef struct {
    TextBuffer *text;
    // The collections being printed, to show cycles as `[...]`.
    Obj *open[NOX_MAX_PRINT_DEPTH];
    int depth;
} Printer;

static void stringifyInto(Printer *printer, Value value, bool quoteStrings);

static bool openCollection(Printer *printer, Obj *object) {
    for (int i = 0; i < printer->depth; i++) {
        if (printer->open[i] == object) {
            noxTextPut(printer->text, "[...]");
            return false;
        }
    }
    if (printer->depth == NOX_MAX_PRINT_DEPTH) {
        noxTextPut(printer->text, "[...]");
        return false;
    }

    printer->open[printer->depth++] = object;
    return true;
}

static void stringifyList(Printer *printer, ObjList *list) {
    if (!openCollection(printer, (Obj *)list)) {
        return;
    }

    noxTextPut(printer->text, "[");
    for (int i = 0; i < list->items.count; i++) {
        if (i > 0) {
            noxTextPut(printer->text, ", ");
        }
        stringifyInto(printer, list->items.values[i], true);
    }
    noxTextPut(printer->text, "]");
    printer->depth--;
}

static void stringifyMap(Printer *printer, ObjMap *map) {
    // A class reads as "class Name", an object as "Name [field = value]".
    if (map->kind == MAP_CLASS) {
        noxTextPut(printer->text, "class ");
        noxTextPut(printer->text, ((ObjClass *)map)->name->chars);
        return;
    }
    if (map->kind == MAP_OBJECT) {
        noxTextPut(printer->text, noxClassOf(map)->name->chars);
        noxTextPut(printer->text, " ");
    }

    if (!openCollection(printer, (Obj *)map)) {
        return;
    }

    if (map->live == 0) {
        noxTextPut(printer->text, map->kind == MAP_OBJECT ? "[]" : "[=]");
        printer->depth--;
        return;
    }

    noxTextPut(printer->text, "[");
    bool first = true;
    int index = 0;
    Value key, value;
    while (noxMapNext(map, &index, &key, &value)) {
        if (!first) {
            noxTextPut(printer->text, ", ");
        }
        first = false;
        // The fields of an object are names; the keys of a map are values.
        stringifyInto(printer, key, map->kind != MAP_OBJECT);
        noxTextPut(printer->text, " = ");
        stringifyInto(printer, value, true);
    }
    noxTextPut(printer->text, "]");
    printer->depth--;
}

// Formats a number: whole numbers a double holds exactly (up to 2^53) in
// full, the rest like "%.14g". NaN and the infinities are spelled out here,
// since C libraries print them differently ("-nan", "nan(ind)", "1.#INF").
static int formatNumber(char *out, size_t size, double number) {
    if (number != number) {
        return snprintf(out, size, "nan");
    }
    if (number - number != 0) {
        return snprintf(out, size, number > 0 ? "inf" : "-inf");
    }

    if (number >= -9007199254740992.0 && number <= 9007199254740992.0 && number == (double)(int64_t)number &&
        !(number == 0 && signbit(number))) {
        int64_t integer = (int64_t)number;
        uint64_t magnitude = integer < 0 ? (uint64_t)-integer : (uint64_t)integer;
        char digits[24];
        int count = 0;
        do {
            digits[count++] = (char)('0' + magnitude % 10);
            magnitude /= 10;
        } while (magnitude != 0);

        int length = 0;
        if (integer < 0) {
            out[length++] = '-';
        }
        while (count > 0) {
            out[length++] = digits[--count];
        }
        out[length] = '\0';
        return length;
    }
    return noxFormatDouble(out, size, 'g', 14, number);
}

static void putFunction(Printer *printer, ObjString *identifier) {
    noxTextPut(printer->text, "<fun ");
    noxTextAppend(printer->text, identifier->chars, identifier->length);
    noxTextPut(printer->text, ">");
}

static void stringifyInto(Printer *printer, Value value, bool quoteStrings) {
    // Not one value more once the text is lost: lists that hold others in
    // two places each, thirty deep, take longer to walk than a text can be.
    if (printer->text->failed) {
        return;
    }
    if (IS_NUMBER(value)) {
        char number[32];
        int length = formatNumber(number, sizeof(number), AS_NUMBER(value));
        noxTextAppend(printer->text, number, length);
        return;
    }
    if (IS_BOOL(value)) {
        noxTextPut(printer->text, AS_BOOL(value) ? "true" : "false");
        return;
    }
    if (!IS_OBJ(value)) {
        noxTextPut(printer->text, "nil");
        return;
    }

    switch (OBJ_TYPE(value)) {
        case OBJ_STRING: {
            ObjString *string = AS_STRING(value);
            if (quoteStrings) {
                noxTextQuote(printer->text, string->chars, string->length, false);
            } else {
                noxTextAppend(printer->text, string->chars, string->length);
            }
            return;
        }
        case OBJ_NATIVE: putFunction(printer, AS_NATIVE(value)->identifier); return;
        case OBJ_FUNCTION: putFunction(printer, AS_FUNCTION(value)->identifier); return;
        case OBJ_CLOSURE: putFunction(printer, AS_CLOSURE(value)->function->identifier); return;
        case OBJ_UPVALUE: noxTextPut(printer->text, "upvalue"); return;
        case OBJ_USERDATA: noxTextPut(printer->text, "userdata"); return;
        case OBJ_FIBER: noxTextPut(printer->text, "fiber"); return;
        case OBJ_LIST: stringifyList(printer, AS_LIST(value)); return;
        case OBJ_MAP: stringifyMap(printer, AS_MAP(value)); return;
        // An error reads as its message.
        case OBJ_ERROR: stringifyInto(printer, OBJ_VAL(AS_ERROR(value)->message), quoteStrings); return;
        case OBJ_RANGE: {
            ObjRange *range = AS_RANGE(value);
            noxTextPut(printer->text, "range(");
            stringifyInto(printer, NUMBER_VAL(range->start), false);
            noxTextPut(printer->text, ", ");
            stringifyInto(printer, NUMBER_VAL(range->end), false);
            if (range->step != 1) {
                noxTextPut(printer->text, ", ");
                stringifyInto(printer, NUMBER_VAL(range->step), false);
            }
            noxTextPut(printer->text, ")");
            return;
        }
    }
}

void noxTextAppendValue(TextBuffer *text, Value value) {
    Printer printer;
    printer.text = text;
    printer.depth = 0;
    stringifyInto(&printer, value, false);
}

ObjString *noxStringifyValue(VM *vm, Value value) {
    if (IS_STRING(value)) {
        return AS_STRING(value);
    }

    if (IS_NUMBER(value)) {
        char number[32];
        int length = formatNumber(number, sizeof(number), AS_NUMBER(value));
        return noxNewString(vm, number, length);
    }

    // The value must stay reachable (on the stack, say) while this runs.
    TextBuffer text = noxTextStart(vm);
    noxTextAppendValue(&text, value);
    return noxTextEnd(&text);
}

ObjString *noxFormatValue(VM *vm, Value value, int flags, int width, int precision) {
    // The longest number is the largest double with every decimal asked for:
    // 309 digits, the point, NOX_FORMAT_MAX_PRECISION decimals and a sign.
    char text[512];
    const char *chars;
    int length;
    bool isFinite = false;

    if (IS_NUMBER(value)) {
        double number = AS_NUMBER(value);
        isFinite = number - number == 0;
        if ((flags & NOX_FORMAT_PRECISION) && isFinite) {
            length = noxFormatDouble(text, sizeof(text), 'f', precision, number);
        } else {
            length = formatNumber(text, sizeof(text), number);
        }
        chars = text;
    } else {
        ObjString *string = noxStringifyValue(vm, value);
        if (string == NULL || string->length >= width) {
            return string;
        }
        chars = string->chars;
        length = string->length;
    }

    if (length >= width) {
        return noxNewString(vm, chars, length);
    }

    // Short of the width, which is at most NOX_FORMAT_MAX_WIDTH.
    char padded[NOX_FORMAT_MAX_WIDTH + 1];
    int padding = width - length;
    if (flags & NOX_FORMAT_LEFT) {
        memcpy(padded, chars, (size_t)length);
        memset(padded + length, ' ', (size_t)padding);
    } else if ((flags & NOX_FORMAT_ZERO) && isFinite) {
        int sign = chars[0] == '-' ? 1 : 0;
        memcpy(padded, chars, (size_t)sign);
        memset(padded + sign, '0', (size_t)padding);
        memcpy(padded + sign + padding, chars + sign, (size_t)(length - sign));
    } else {
        memset(padded, ' ', (size_t)padding);
        memcpy(padded + padding, chars, (size_t)length);
    }
    return noxNewString(vm, padded, width);
}

ObjUserdata *noxNewUserdata(VM *vm, size_t size, const char *tag, NoxFinalizer finalizer) {
    ObjUserdata *userdata = (ObjUserdata *)noxAllocateObject(vm, sizeof(ObjUserdata) + size, OBJ_USERDATA);
    userdata->tag = tag;
    userdata->finalizer = finalizer;
    userdata->size = size;
    memset(userdata->data, 0, size);
    return userdata;
}

ObjList *noxNewList(VM *vm) {
    ObjList *list = ALLOCATE_OBJ(vm, ObjList, OBJ_LIST);
    memset(&list->items, 0, sizeof(list->items));
    list->scanned = 0;
    return list;
}

void noxListInsert(VM *vm, ObjList *list, int position, Value value) {
    size_t after = (size_t)(list->items.count - position);
    noxWriteValueArray(vm, &list->items, NIL_VAL);  // Make room.
    Value *place = list->items.values + position;
    memmove(place + 1, place, sizeof(Value) * after);
    noxBarrier(vm, value);
    *place = value;  // (Items only moved toward the end: noxListReordered.)
}

void noxListRemove(ObjList *list, int position) {
    Value *place = list->items.values + position;
    list->items.count--;
    memmove(place, place + 1, sizeof(Value) * (size_t)(list->items.count - position));
    noxListReordered(list);
}

ObjRange *noxNewRange(VM *vm, double start, double end, double step) {
    ObjRange *range = ALLOCATE_OBJ(vm, ObjRange, OBJ_RANGE);
    range->start = start;
    range->end = end;
    range->step = step;
    return range;
}

// How many numbers the range holds, capped at INT_MAX.
ObjError *noxNewError(VM *vm, ObjString *kind, ObjString *message, Value value) {
    ObjError *error = ALLOCATE_OBJ(vm, ObjError, OBJ_ERROR);
    error->kind = kind;
    error->message = message;
    error->value = value;
    error->frames = NULL;
    error->frameCount = 0;
    error->frameCapacity = 0;
    return error;
}

void noxErrorReserveFrames(VM *vm, ObjError *error, int count) {
    if (count > 0) {
        ErrorFrame *frames = ALLOCATE_ARRAY(vm, ErrorFrame, count);
        error->frames = frames;
        error->frameCapacity = count;
    }
}

int noxRangeCount(ObjRange *range) {
    double count = ceil((range->end - range->start) / range->step);
    if (!(count > 0)) {
        return 0;  // Empty, or a NaN bound.
    }
    return count >= INT_MAX ? INT_MAX : (int)count;
}

ObjMap *noxNewMap(VM *vm) {
    ObjMap *map = ALLOCATE_OBJ(vm, ObjMap, OBJ_MAP);
    noxInitMapEntries(map);
    map->parent = NULL;
    map->kind = MAP_PLAIN;
    return map;
}

ObjClass *noxNewClass(VM *vm, ObjString *name) {
    ObjClass *klass = ALLOCATE_OBJ(vm, ObjClass, OBJ_MAP);
    noxInitMapEntries(&klass->map);
    klass->map.parent = NULL;
    klass->map.kind = MAP_CLASS;
    klass->name = name;
    klass->path = name;
    klass->fields = NULL;
    klass->init = NULL;
    memset(&klass->initializers, 0, sizeof(klass->initializers));
    klass->requiredCount = 0;

    noxPush(vm, OBJ_VAL(klass));
    klass->fields = noxNewMap(vm);
    // Making the map may have had the collector look at the class already.
    noxBarrierObject(vm, (Obj *)klass->fields);
    noxPop(vm);
    return klass;
}

ObjMap *noxNewEmptyObject(VM *vm, ObjClass *klass) {
    ObjMap *object = noxNewMap(vm);
    object->kind = MAP_OBJECT;
    object->parent = &klass->map;
    return object;
}

ObjMap *noxNewObject(VM *vm, ObjClass *klass) {
    ObjMap *object = noxNewEmptyObject(vm, klass);

    ObjMap *fields = klass->fields;
    if (fields->entryCount <= MAP_INLINE_ENTRIES && fields->index == NULL) {
        // The usual, small object: its fields fit in the object itself, so
        // nothing more is allocated.
        memcpy(object->entries, fields->entries, sizeof(MapEntry) * (size_t)fields->entryCount);
        object->entryCount = fields->entryCount;
        object->live = fields->live;
        return object;
    }

    noxPush(vm, OBJ_VAL(object));
    noxMapCopyEntries(vm, object, fields);
    noxPop(vm);
    return object;
}

ObjNative *noxNewNative(VM *vm, NoxCFunction function, ObjString *identifier, int upvalueCount) {
    size_t size = sizeof(ObjNative) + sizeof(Value) * (size_t)upvalueCount;
    ObjNative *native = (ObjNative *)noxAllocateObject(vm, size, OBJ_NATIVE);

    native->identifier = identifier;
    native->function = function;
    native->minArgs = 0;
    native->maxArgs = -1;
    native->upvalueCount = upvalueCount;
    for (int i = 0; i < upvalueCount; i++) {
        native->upvalues[i] = NIL_VAL;
    }

    return native;
}

ObjFunction *noxNewFunction(VM *vm, ObjString *identifier) {
    ObjFunction *function = ALLOCATE_OBJ(vm, ObjFunction, OBJ_FUNCTION);

    function->identifier = identifier;
    function->module = identifier;
    noxInitChunk(&function->chunk);
    function->arity = 0;
    function->defaults = 0;
    function->topLevel = false;
    function->inModule = false;
    function->upvalueCount = 0;
    function->maxSlots = 1;

    return function;
}

ObjUpvalue *noxNewUpvalue(VM *vm, Value *slot) {
    ObjUpvalue *upvalue = ALLOCATE_OBJ(vm, ObjUpvalue, OBJ_UPVALUE);
    upvalue->location = slot;
    upvalue->closed = NIL_VAL;
    upvalue->next = NULL;
    upvalue->fiber = vm->fiber;
    return upvalue;
}

ObjClosure *noxNewClosure(VM *vm, ObjFunction *function) {
    ObjUpvalue **upvalues = ALLOCATE_ARRAY(vm, ObjUpvalue *, function->upvalueCount);

    for (int i = 0; i < function->upvalueCount; i++) {
        upvalues[i] = NULL;
    }

    ObjClosure *closure = ALLOCATE_OBJ(vm, ObjClosure, OBJ_CLOSURE);
    closure->function = function;
    closure->upvalues = upvalues;
    closure->upvalueCount = function->upvalueCount;

    return closure;
}

void noxFreeObject(VM *vm, Obj *object) {
    NOX_ASSERT(object->type <= OBJ_ERROR);
#ifdef DEBUG_TRACE_MEMORY
    printf("Free     %ld %p %d.\n", (long int)object->size, (void *)object, object->type);
#endif

    switch (object->type) {
        case OBJ_STRING: {
            ObjString *string = (ObjString *)object;
            if (string->interned) {
                // The set of interned strings must not find it any more.
                noxStringSetRemove(&vm->strings, string);
            }
            if (!IS_INLINE_STRING(string) && string->owner == NULL) {
                FREE_ARRAY(vm, char, string->chars, string->capacity);
            }
            // A short string's allocation includes its bytes.
            noxReallocate(vm, object, object->size, 0);
            break;
        }
        case OBJ_NATIVE: {
            noxReallocate(vm, object, sizeof(ObjNative) + sizeof(Value) * (size_t)((ObjNative *)object)->upvalueCount, 0);
            break;
        }
        case OBJ_FUNCTION: {
            ObjFunction *function = (ObjFunction *)object;
            noxFreeChunk(vm, &function->chunk);
            FREE(vm, ObjFunction, object);
            break;
        }
        case OBJ_UPVALUE: {
            FREE(vm, ObjUpvalue, object);
            break;
        }
        case OBJ_CLOSURE: {
            ObjClosure *closure = (ObjClosure *)object;
            FREE_ARRAY(vm, ObjUpvalue *, closure->upvalues, closure->upvalueCount);
            FREE(vm, ObjClosure, object);
            break;
        }
        case OBJ_USERDATA: {
            ObjUserdata *userdata = (ObjUserdata *)object;
            if (userdata->finalizer != NULL) {
                userdata->finalizer(userdata->data);
            }
            noxReallocate(vm, object, sizeof(ObjUserdata) + userdata->size, 0);
            break;
        }
        case OBJ_LIST: {
            FREE_LIST(vm, Value, ((ObjList *)object)->items);
            FREE(vm, ObjList, object);
            break;
        }
        case OBJ_MAP: {
            noxFreeMapEntries(vm, (ObjMap *)object);
            if (((ObjMap *)object)->kind == MAP_CLASS) {
                FREE_LIST(vm, Value, ((ObjClass *)object)->initializers);
                FREE(vm, ObjClass, object);
            } else {
                FREE(vm, ObjMap, object);
            }
            break;
        }
        case OBJ_FIBER: {
            noxFreeExecState(vm, &((ObjFiber *)object)->state);
            FREE(vm, ObjFiber, object);
            break;
        }
        case OBJ_RANGE: {
            FREE(vm, ObjRange, object);
            break;
        }
        case OBJ_ERROR: {
            ObjError *error = (ObjError *)object;
            FREE_ARRAY(vm, ErrorFrame, error->frames, error->frameCapacity);
            FREE(vm, ObjError, object);
            break;
        }
    }
}
