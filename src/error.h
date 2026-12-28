#ifndef nox_error_h
#define nox_error_h

#include "vm.h"

/* The errors of a running script: how one is raised, and what it says of
   the values at fault. The operands are named where they came from: "local
   'x' is nil". */

// The right form, the end of an error: "A new list equals no other; write
// 'same(a, b)'". Only where no slip of the pen can have led to the error.
#define NOX_FORM "; write '"
#define NOX_WRITE(form) NOX_FORM form "'"

// Raises an error of [kind] ("type", "index", ...; see docs/language.md).
void noxRuntimeError(VM *vm, const char *kind, const char *message, ...);
void noxMemoryError(VM *vm);
// Raises [value], from error() or nox_raise.
void noxRaiseValue(VM *vm, Value value, const char *kind);
// Raises an error that no try block catches.
void noxStopScript(VM *vm, const char *kind, const char *message);
// The field [name] of an error; nil for one it does not have.
Value noxErrorField(VM *vm, ObjError *error, ObjString *name);

// "nil", "a string", "a list".
const char *noxDescribeType(Value value);
// The operand [value], [depth] values below the top of the stack, has the
// wrong type; [role] is what to call it when its origin is not known.
void noxOperandError(VM *vm, const char *message, Value value, int depth, const char *role);
// A binary operator does not take the two values on top of the stack, or
// the one there when its right operand is a constant number.
void noxNumberOperandsError(VM *vm);
void noxNumberConstError(VM *vm);
void noxAddOperandsError(VM *vm);
void noxComparisonError(VM *vm);
void noxComparisonConstError(VM *vm);
void noxConcatError(VM *vm);
// An object, a class or a module has no such member, or a private one.
// How many arguments a function takes, from [min] to [max] (-1: any number),
// as the errors about a call say it: "1 argument", "at least 2 arguments",
// "1 to 3 arguments". Written into [text], whose characters it returns.
typedef struct {
    char chars[48];
} ArityText;
const char *noxArity(ArityText *text, int min, int max);

const char *noxModuleName(VM *vm, ObjMap *map);
void noxMemberError(VM *vm, ObjMap *map, Value key, const char *what);
void noxPrivateError(VM *vm, ObjMap *map, Value key);

#endif
