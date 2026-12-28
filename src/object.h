#ifndef nox_object_h
#define nox_object_h

#include "chunk.h"
#include "common.h"
#include "map.h"
#include "nox.h"
#include "value.h"

typedef enum eObjType {
    OBJ_STRING,
    OBJ_NATIVE,
    OBJ_FUNCTION,
    OBJ_UPVALUE,
    OBJ_CLOSURE,
    OBJ_USERDATA,
    OBJ_LIST,
    OBJ_MAP,
    OBJ_FIBER,
    OBJ_RANGE,
    OBJ_ERROR
} ObjType;

// The collector's colors. An object is born with the VM's current white;
// marking turns it black; the sweep frees what has the other white.
#define GC_WHITE0 0
#define GC_WHITE1 1
#define GC_BLACK  2

// What the collector of a stress build is checking instead of marking.
#define GC_VERIFY_MARKS 1  // Nothing black refers to anything white.
#define GC_VERIFY_HEAP  2  // Every reference is to an object of the heap.

// The start of every object: 16 bytes where pointers have eight.
struct sObj {
    struct sObj *next;
    // The bytes of the allocation, for the collector's pacing and for
    // freeing a short string; an object of 4 GB or more (only a userdata
    // can be one) says the most this holds.
    uint32_t size;
    uint8_t type;  // An ObjType.
    uint8_t mark;  // GC_WHITE0, GC_WHITE1 or GC_BLACK.
};

// An interned string is the one object with its content, so two of them
// are equal only if they are the same object. Interned are the short
// strings (up to NOX_SHORT_STRING bytes) that work as names: those in the
// source, those the host names things by, and every short string that
// becomes the key of a map (noxInternString). Looking a name up is then
// comparing pointers.
//
// The strings a program computes (str(i), a .. b, the pieces of a split)
// are not interned when they are made: most are never a key, and putting
// each into the set of interned strings, and taking it out again when it
// dies, cost more than making it. They compare by content (see
// noxStringsEqual), and their hash is computed the first time it is needed.
// Long strings are never interned.
#define NOX_SHORT_STRING 40

struct sObjString {
    Obj obj;
    int length;
    uint32_t hash;
    char *chars;
    // Appending in place: a long string made by `..` gets a buffer with room
    // to spare. Concatenating onto it again writes into that room, and the
    // new string takes the buffer over: the old one becomes a view of its
    // first [length] bytes, kept valid by [owner] (the string that has the
    // buffer now, or a later view of it). A view's bytes are not followed by
    // a NUL; noxCString gives it its own buffer when C needs one.
    ObjString *owner;  // NULL when this string owns its buffer.
    int capacity;      // Bytes in the buffer, if this string owns it.
    bool hashed;
    // Starts with an underscore: as a member of a class, private to the code
    // written inside classes (see OP_GET_GUARDED).
    bool isPrivate;
    bool exposed;  // C code holds its chars: never append in place.
    bool interned;
};

typedef struct sObjNative {
    Obj obj;
    ObjString *identifier;
    NoxCFunction function;
    // How many arguments it takes; a maxArgs of -1 is any number.
    int minArgs;
    int maxArgs;
    // Values the host bound to the function when it made it.
    int upvalueCount;
    Value upvalues[];
} ObjNative;

typedef struct sObjFunction {
    Obj obj;
    ObjString *identifier;
    // The name the source it was compiled from was given: the script's or
    // the module's. For the top-level function it is the identifier too.
    ObjString *module;
    Chunk chunk;
    int arity;
    int defaults;  // How many of its last parameters have a default value.
    int upvalueCount;
    int maxSlots;  // The most stack slots the function needs, including slot zero.
    bool topLevel; // The code of a script or module, not a function in it.
    bool inModule; // Compiled as part of a module, not of a script.
} ObjFunction;

typedef struct sObjFiber ObjFiber;  // Defined in vm.h.

typedef struct sObjUpvalue {
    Obj obj;
    struct sObjUpvalue *next;
    Value *location;
    Value closed;
    // While open, the fiber whose stack [location] points into (NULL for the
    // main stack). Reaching the upvalue keeps that stack alive.
    ObjFiber *fiber;
} ObjUpvalue;

typedef struct sObjClosure {
    Obj obj;
    ObjFunction *function;
    ObjUpvalue **upvalues;
    int upvalueCount;
} ObjClosure;

// A block of memory owned by C code, freed (after its finalizer runs) when the
// GC finds it unreachable.
typedef struct sObjUserdata {
    Obj obj;
    const char *tag;
    NoxFinalizer finalizer;
    size_t size;
    union {
        // Forces the data to be aligned for any C type.
        double d;
        long long l;
        void *p;
    } data[];
} ObjUserdata;

// A growable array of values, indexed from 0.
typedef struct sObjList {
    Obj obj;
    ValueArray items;
    // The collector marks a long list a piece at a time: how many of the
    // items it has done, while the list waits on the gray stack for the rest
    // (0 otherwise). See noxListReordered.
    int scanned;
} ObjList;

// What a map is to a script. A class and an object made from one are maps
// with rules of their own on top: an object has exactly the fields its class
// declares, and a class cannot be changed once declared.
typedef enum {
    MAP_PLAIN,
    MAP_CLASS,   // An ObjClass; its entries are its functions, inherited ones too.
    MAP_OBJECT,  // Its entries are its fields; its functions are those of its class.
    MAP_MODULE,  // A registered module: a map nothing can be added to,
                 // changed in or read a missing key from.
} MapKind;

// A hash table from any value but nil and NaN to any value but nil. Entries
// are kept in insertion order in a dense array; the hash index maps a key to
// its position there.
struct sObjMap {
    Obj obj;
    MapEntry *entries;  // Deleted entries keep a nil key until compacted.
    int entryCount;     // Used entries, deleted ones included.
    int entryCapacity;
    int live;           // Entries, which is what `#` reports.
    int scanned;        // Entries the collector has marked so far (as in ObjList).
    int kind;           // A MapKind.
    int indexCapacity;  // Always zero or a power of two.
    int32_t *index;     // MAP_EMPTY, MAP_DELETED or a position in entries.
    struct sObjMap *parent;  // The class of an object, what a class inherits from, or NULL.
    MapEntry inlineEntries[MAP_INLINE_ENTRIES];  // Where entries points at first.
};

// How many fields an object can have, inherited ones included.
#define NOX_MAX_FIELDS 255

// What a `class` declaration makes: a map of the class's functions with what it
// takes to make objects.
// An object starts as a copy of [fields] (every field of the class and of
// its ancestors, in order, with nil or its constant initial value); then the
// [initializers] run on it, oldest ancestor's first, to give the fields
// whose initial value has to be computed theirs.
typedef struct sObjClass {
    ObjMap map;
    ObjString *name;
    // Where a program finds it again (serial): "module.Name" for a class a
    // module declares, the name for one of a script.
    ObjString *path;
    ObjMap *fields;
    ValueArray initializers;  // Closures taking the new object.
    ObjClosure *init;         // Its own `init` or an inherited one, or NULL.
    // Where in [fields] those without an initial value are. Without an init,
    // the call that makes an object gives them their values, in this order.
    uint8_t required[NOX_MAX_FIELDS];
    int requiredCount;
} ObjClass;

// How many values a call of the class takes: from [least] to [most].
static inline void noxClassArity(const ObjClass *klass, int *least, int *most) {
    const ObjFunction *init = klass->init != NULL ? klass->init->function : NULL;
    *most = init != NULL ? init->arity - 1 : klass->requiredCount;  // Without self.
    *least = init != NULL ? *most - init->defaults : *most;
}

// The numbers start, start + step, ... up to but not including end. What
// range() makes; immutable, so a for-in loop can step through it without
// building a list.
typedef struct sObjRange {
    Obj obj;
    double start;
    double end;
    double step;  // Never zero.
} ObjRange;

// One line of an error's stack trace: a function and the line it was at, a
// C function ([native], which has no line), or with both NULL a note that
// [line] frames were left out.
typedef struct sErrorFrame {
    ObjFunction *function;
    struct sObjNative *native;
    int line;
} ErrorFrame;

// What a try's else block receives. Scripts read its fields with `.`: kind,
// message, value, line and trace. It cannot be changed.
typedef struct sObjError {
    Obj obj;
    ObjString *kind;     // "type", "index", ...: what scripts branch on.
    ObjString *message;  // What an uncaught error reports.
    Value value;         // What was given to error(), or nil.
    ErrorFrame *frames;  // Where it was raised, innermost first.
    int frameCount;
    int frameCapacity;
} ObjError;

#define OBJ_TYPE(value) (AS_OBJ(value)->type)

static inline bool isObjType(Value value, ObjType type) {
    return IS_OBJ(value) && OBJ_TYPE(value) == type;
}

#define IS_OBJ_TYPE(value, type) (isObjType(value, type))

#define IS_STRING(value)   (IS_OBJ_TYPE(value, OBJ_STRING))
#define IS_NATIVE(value)   (IS_OBJ_TYPE(value, OBJ_NATIVE))
#define IS_FUNCTION(value) (IS_OBJ_TYPE(value, OBJ_FUNCTION))
#define IS_CLOSURE(value)  (IS_OBJ_TYPE(value, OBJ_CLOSURE))
#define IS_USERDATA(value) (IS_OBJ_TYPE(value, OBJ_USERDATA))
#define IS_LIST(value)     (IS_OBJ_TYPE(value, OBJ_LIST))
#define IS_MAP(value)      (IS_OBJ_TYPE(value, OBJ_MAP))
#define IS_RANGE(value)    (IS_OBJ_TYPE(value, OBJ_RANGE))
#define IS_FIBER(value)    (IS_OBJ_TYPE(value, OBJ_FIBER))
#define IS_ERROR(value)    (IS_OBJ_TYPE(value, OBJ_ERROR))

// In a test build (NOX_ASSERTS) a cast checks that the value is an object
// of the type it casts to.
#ifdef NOX_ASSERTS
static inline Obj *noxCheckObjType(Value value, ObjType type, const char *file, int line) {
    if (!isObjType(value, type)) {
        noxAssertFailed("the value is an object of the type cast to", file, line);
    }
    return AS_OBJ(value);
}
    #define AS_OBJ_OF(value, type) noxCheckObjType(value, type, __FILE__, __LINE__)
#else
    #define AS_OBJ_OF(value, type) AS_OBJ(value)
#endif

#define AS_STRING(value)   ((ObjString *)AS_OBJ_OF(value, OBJ_STRING))
#define AS_NATIVE(value)   ((ObjNative *)AS_OBJ_OF(value, OBJ_NATIVE))
#define AS_FUNCTION(value) ((ObjFunction *)AS_OBJ_OF(value, OBJ_FUNCTION))
#define AS_CLOSURE(value)  ((ObjClosure *)AS_OBJ_OF(value, OBJ_CLOSURE))
#define AS_USERDATA(value) ((ObjUserdata *)AS_OBJ_OF(value, OBJ_USERDATA))
#define AS_LIST(value)     ((ObjList *)AS_OBJ_OF(value, OBJ_LIST))
#define AS_MAP(value)      ((ObjMap *)AS_OBJ_OF(value, OBJ_MAP))
#define IS_CLASS(value)    (IS_MAP(value) && AS_MAP(value)->kind == MAP_CLASS)
#define IS_OBJECT(value)   (IS_MAP(value) && AS_MAP(value)->kind == MAP_OBJECT)
#define AS_CLASS(value)    ((ObjClass *)AS_OBJ_OF(value, OBJ_MAP))
#define AS_FIBER(value)    ((ObjFiber *)AS_OBJ_OF(value, OBJ_FIBER))
#define AS_RANGE(value)    ((ObjRange *)AS_OBJ_OF(value, OBJ_RANGE))
#define AS_ERROR(value)    ((ObjError *)AS_OBJ_OF(value, OBJ_ERROR))

// What kind of value it is to a script, as a number: a NoxType, or one of
// those after them for a map that is a class, an object or a module.
int noxKindOf(Value value);
// The name of a kind, as `type` gives it; the kind with a name, or -1.
const char *noxNameOfKind(int kind);
int noxFindKind(const char *name, int length);
// How a message refers to a value: "nil", "a string", "an object".
const char *noxDescribeType(Value value);

// A string with a copy of [chars], interned if it is short: for names.
ObjString *noxCopyString(VM *vm, const char *chars, int length);
// A string with a copy of [chars] that is not interned: for what a program
// computes.
ObjString *noxNewString(VM *vm, const char *chars, int length);
// Like noxNewString, but takes over the buffer [chars] (of length + 1
// bytes, from ALLOCATE_ARRAY).
ObjString *noxTakeString(VM *vm, char *chars, int length);
// The interned string with the content of the short string [string]:
// itself, interned by this if there was none. [string] must be reachable:
// this may allocate.
ObjString *noxInternString(VM *vm, ObjString *string);
uint32_t noxHashChars(const char *chars, int length);
ObjString *noxConcatStrings(VM *vm, ObjString *a, ObjString *b);
size_t noxConcatSize(ObjString *a, ObjString *b);
int noxCompareStrings(ObjString *a, ObjString *b);
// The position of the first [part] in [whole] at or after [start], or -1.
int noxFindInString(const ObjString *whole, const ObjString *part, int start);
ObjString *noxConcatShort(VM *vm, Value a, Value b);
const char *noxCString(VM *vm, ObjString *string);

static inline uint32_t noxStringHash(ObjString *string) {
    if (!string->hashed) {
        string->hash = noxHashChars(string->chars, string->length);
        string->hashed = true;
    }
    return string->hash;
}

// Equal content. Short strings are interned, so different objects differ.
static inline bool noxStringsEqual(ObjString *a, ObjString *b) {
    return a == b ||
           (!(a->interned && b->interned) && a->length == b->length && memcmp(a->chars, b->chars, (size_t)a->length) == 0);
}

// Text put together piece by piece, for a string of whatever length comes of
// it. Start with noxTextStart; end with noxTextEnd or noxTextDrop. It grows
// through the collector: what the pieces come from must be reachable.
typedef struct {
    VM *vm;
    char *chars;
    int length;
    int capacity;
    // It did not fit in a string or in the memory there is. What follows is
    // dropped and there is no string.
    bool failed;
    bool tooLong;  // Not in a string, whatever the memory.
} TextBuffer;

TextBuffer noxTextStart(VM *vm);
// Room for [count] more bytes after the last one; false if there is none.
bool noxTextRoom(TextBuffer *text, uint64_t count);
static inline void noxTextAppend(TextBuffer *text, const char *chars, int length) {
    if ((size_t)text->length + (size_t)length < (size_t)text->capacity || noxTextRoom(text, (uint64_t)length)) {
        NOX_ASSERT(text->chars != NULL);
        memcpy(text->chars + text->length, chars, (size_t)length);
        text->length += length;
    }
}
static inline void noxTextPut(TextBuffer *text, const char *chars) {
    noxTextAppend(text, chars, (int)strlen(chars));
}
// Appends as printf writes.
void noxTextFormat(TextBuffer *text, const char *format, ...);
// Appends the string form of a value, as print shows it.
void noxTextAppendValue(TextBuffer *text, Value value);
// Appends these bytes in quotes, with the escapes of a string literal of
// Nox, or of JSON.
void noxTextQuote(TextBuffer *text, const char *chars, int length, bool json);
// Gives the memory back; the text has failed.
void noxTextDrop(TextBuffer *text);
// The text as a string, or NULL if it failed.
ObjString *noxTextEnd(TextBuffer *text);
// The text pushed as a string; false, and nothing pushed, if it failed.
bool noxTextPush(TextBuffer *text);

// The string form of a value. NULL when it is too long for a string or for
// the memory there is.
ObjString *noxStringifyValue(VM *vm, Value value);

// The format of an interpolated value, "%(value:-08.3)": what OP_FORMAT
// carries in its first operand, before the width and the precision.
#define NOX_FORMAT_LEFT      1  // Padding goes after the text, not before.
#define NOX_FORMAT_ZERO      2  // A number is padded with zeros after its sign.
#define NOX_FORMAT_PRECISION 4  // A number gets that many decimals.
#define NOX_FORMAT_MAX_WIDTH     255
#define NOX_FORMAT_MAX_PRECISION 99

// The string form of [value], which is a number if [flags] has a precision,
// at least [width] bytes wide. NULL if memory ran out.
ObjString *noxFormatValue(VM *vm, Value value, int flags, int width, int precision);

ObjNative *noxNewNative(VM *vm, NoxCFunction function, ObjString *identifier, int upvalueCount);
ObjUserdata *noxNewUserdata(VM *vm, size_t size, const char *tag, NoxFinalizer finalizer);
ObjFunction *noxNewFunction(VM *vm, ObjString *identifier);
ObjUpvalue *noxNewUpvalue(VM *vm, Value *slot);
ObjClosure *noxNewClosure(VM *vm, ObjFunction *function);
Obj *noxAllocateObject(VM *vm, size_t size, ObjType type);
ObjList *noxNewList(VM *vm);
// Puts [value], which the collector can reach, before [position] (0 to the
// number of items; there is room: noxValueArrayRoom).
void noxListInsert(VM *vm, ObjList *list, int position, Value value);
// Takes out the item at [position], which is there.
void noxListRemove(ObjList *list, int position);
ObjRange *noxNewRange(VM *vm, double start, double end, double step);
int noxRangeCount(ObjRange *range);
ObjMap *noxNewMap(VM *vm);
// A new class without functions or fields. [name] must be reachable.
ObjClass *noxNewClass(VM *vm, ObjString *name);
// A new object of the class with its fields at their constant initial
// values; the initializers have yet to run. [klass] must be reachable.
ObjMap *noxNewObject(VM *vm, ObjClass *klass);
// An object of [klass] without even the fields the class starts it with.
ObjMap *noxNewEmptyObject(VM *vm, ObjClass *klass);
// The class of an object, or the class itself.
static inline ObjClass *noxClassOf(ObjMap *map) {
    return (ObjClass *)(map->kind == MAP_OBJECT ? map->parent : map);
}
// A new error without a trace. Its parts must be reachable during the call.
ObjError *noxNewError(VM *vm, ObjString *kind, ObjString *message, Value value);
// Room for [count] trace frames. The error must be reachable.
void noxErrorReserveFrames(VM *vm, ObjError *error, int count);

void noxFreeObject(VM *vm, Obj *object);

#endif
