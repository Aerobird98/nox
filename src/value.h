#ifndef nox_value_h
#define nox_value_h

#include "common.h"

typedef struct sObj Obj;
typedef struct sObjString ObjString;

// NaN boxing packs every value into the 64 bits of a double: numbers are
// stored as themselves, and everything else hides in the unused payload of
// a quiet NaN. Values are half the size of a tagged union, which makes the
// stack, lists and maps smaller and faster. Pointers must fit in 48 bits
// (true on today's 64-bit platforms, and trivially on 32-bit ones; on
// Android, nox_new turns off the tag Bionic puts in the top byte). Build
// with NOX_NAN_BOXING=0 for the portable tagged union.
#ifndef NOX_NAN_BOXING
    #define NOX_NAN_BOXING 1
#endif

typedef double Number;

#if NOX_NAN_BOXING

typedef uint64_t Value;

#define NOX_SIGN_BIT ((uint64_t)0x8000000000000000)
#define NOX_QNAN     ((uint64_t)0x7ffc000000000000)

#define NOX_TAG_NIL       1
#define NOX_TAG_FALSE     2
#define NOX_TAG_TRUE      3
#define NOX_TAG_UNDEFINED 4  // Internal: a global slot not defined yet. Never escapes.

#define NIL_VAL       ((Value)(NOX_QNAN | NOX_TAG_NIL))
#define FALSE_VAL     ((Value)(NOX_QNAN | NOX_TAG_FALSE))
#define TRUE_VAL      ((Value)(NOX_QNAN | NOX_TAG_TRUE))
#define UNDEFINED_VAL ((Value)(NOX_QNAN | NOX_TAG_UNDEFINED))

#define IS_NUMBER(value)    (((value) & NOX_QNAN) != NOX_QNAN)
#define IS_NIL(value)       ((value) == NIL_VAL)
#define IS_BOOL(value)      (((value) | 1) == TRUE_VAL)
#define IS_OBJ(value)       (((value) & (NOX_QNAN | NOX_SIGN_BIT)) == (NOX_QNAN | NOX_SIGN_BIT))
#define IS_UNDEFINED(value) ((value) == UNDEFINED_VAL)

#ifdef NOX_ASSERTS
    #define AS_NUMBER(value) noxCheckNumber(value, __FILE__, __LINE__)
#else
    #define AS_NUMBER(value) noxValueToNumber(value)
#endif
#define AS_BOOL(value)   ((value) == TRUE_VAL)
#define AS_OBJ(value)    ((Obj *)(uintptr_t)((value) & ~(NOX_SIGN_BIT | NOX_QNAN)))

#define NUMBER_VAL(number) noxNumberToValue(number)
#define BOOL_VAL(boolean)  ((boolean) ? TRUE_VAL : FALSE_VAL)
#define OBJ_VAL(object)    ((Value)(NOX_SIGN_BIT | NOX_QNAN | (uint64_t)(uintptr_t)(object)))

static inline double noxValueToNumber(Value value) {
    double number;
    memcpy(&number, &value, sizeof(number));
    return number;
}

static inline Value noxNumberToValue(double number) {
    Value value;
    memcpy(&value, &number, sizeof(value));
    return value;
}

#else

typedef enum eValueType {
    VAL_NUMBER,
    VAL_BOOL,
    VAL_NIL,
    VAL_OBJ,
    VAL_UNDEFINED  // Internal: a global slot not defined yet. Never escapes.
} ValueType;

typedef struct sValue {
    ValueType type;
    union uAs {
        bool boolean;
        Number number;
        Obj *obj;
    } As;
} Value;

#define IS_NUMBER(value)    ((value).type == VAL_NUMBER)
#define IS_BOOL(value)      ((value).type == VAL_BOOL)
#define IS_NIL(value)       ((value).type == VAL_NIL)
#define IS_OBJ(value)       ((value).type == VAL_OBJ)
#define IS_UNDEFINED(value) ((value).type == VAL_UNDEFINED)

#ifdef NOX_ASSERTS
    #define AS_NUMBER(value) noxCheckNumber(value, __FILE__, __LINE__)
#else
    #define AS_NUMBER(value) ((value).As.number)
#endif
#define AS_BOOL(value)   ((value).As.boolean)
#define AS_OBJ(value)    ((value).As.obj)

#define NUMBER_VAL(value) ((Value){VAL_NUMBER, {.number = value}})
#define BOOL_VAL(value)   ((Value){VAL_BOOL, {.boolean = value}})
#define NIL_VAL           ((Value){VAL_NIL, {.number = 0}})
#define OBJ_VAL(object)   ((Value){VAL_OBJ, {.obj = (Obj *)object}})
#define UNDEFINED_VAL     ((Value){VAL_UNDEFINED, {.number = 0}})

#endif

#ifdef NOX_ASSERTS
// AS_NUMBER of a test build: the value must be a number.
static inline double noxCheckNumber(Value value, const char *file, int line) {
    if (!IS_NUMBER(value)) {
        noxAssertFailed("the value is a number", file, line);
    }
    #if NOX_NAN_BOXING
    return noxValueToNumber(value);
    #else
    return value.As.number;
    #endif
}
#endif

typedef struct sValueArray {
    int count;
    int capacity;
    Value *values;
} ValueArray;

void noxInitValueArray(ValueArray *array);
void noxWriteValueArray(VM *vm, ValueArray *array, Value value);
/* Whether [extra] more values can be written: false when the array would
   have to grow and there is no memory for that. Code that can raise an error
   asks before it writes; may start a collection. */
bool noxValueArrayRoom(VM *vm, ValueArray *array, int extra);
void noxFreeValueArray(VM *vm, ValueArray *array);

// Different objects that are still equal: long strings with the same
// content (short strings are interned, see object.h).
bool noxObjectsEqual(Obj *a, Obj *b);

// Inline: it is on the hot path of ==, map lookups and match.
static inline bool noxValuesEqual(Value a, Value b) {
#if NOX_NAN_BOXING
    // Numbers compare as numbers (NaN differs from itself, -0 equals 0);
    // everything else is equal when the bits are (strings are interned).
    if (IS_NUMBER(a) && IS_NUMBER(b)) {
        return AS_NUMBER(a) == AS_NUMBER(b);
    }
    if (a == b) {
        return true;
    }
    return IS_OBJ(a) && IS_OBJ(b) && noxObjectsEqual(AS_OBJ(a), AS_OBJ(b));
#else
    if (a.type != b.type) {
        return false;
    }
    switch (a.type) {
        case VAL_NUMBER:
            return AS_NUMBER(a) == AS_NUMBER(b);
        case VAL_BOOL:
            return AS_BOOL(a) == AS_BOOL(b);
        case VAL_OBJ:
            return AS_OBJ(a) == AS_OBJ(b) || noxObjectsEqual(AS_OBJ(a), AS_OBJ(b));
        case VAL_NIL:
        case VAL_UNDEFINED:
            return true;
    }
    return false;
#endif
}

static inline bool noxValueFalsey(Value value) {
    return IS_NIL(value) || (IS_BOOL(value) && !AS_BOOL(value));
}

#endif
