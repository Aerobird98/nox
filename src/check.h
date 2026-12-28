#ifndef nox_check_h
#define nox_check_h

#include "common.h"
#include "lexer.h"
#include "nox.h"

// What nox_check finds out while the compiler works (see check.c). The VM
// has one only during a check; the compiler tells it things when it does.
typedef struct sCheck Check;

// Compiles [source] and every module it imports, running nothing, and
// reports what looks like a mistake. True if there was nothing to report.
// With [nameFn], tells it every name once the check is done (Observer: the
// check is the subject, nox_check_names hands it its observer).
bool noxCheck(VM *vm, const char *name, const char *source, NoxNameFn nameFn, void *nameData);

/* What the compiler tells a check, all of it about the script or module it
   is compiling. A token says what something is called and where that is. */

// A variable: the global in [slot], or (-1) a local variable declared as
// [function], a number of noxCheckFunction (-1: as anything else).
typedef struct sCheckVariable {
    int slot;
    int function;
} CheckVariable;

// Reports a finding at [where].
void noxCheckWarn(VM *vm, const Token *where, const char *format, ...);

// An import of the module [path], which is written at [where]: gives the
// number the check knows the module by. [topLevel] says it runs as soon as
// the script does, not later in a function; [slot] is the global variable
// it binds, or -1 for a local one.
int noxCheckImport(VM *vm, const char *path, int length, const Token *where, bool topLevel, int slot);
// Where the check keeps which module the global variable in [slot] was
// bound to by an import: a number of noxCheckImport, or -1.
int *noxCheckGlobalImport(VM *vm, int slot);
// `module.field` is read, called with [args] arguments (-1: not called) or
// assigned to; the module is a number of noxCheckImport.
void noxCheckMember(VM *vm, int module, const Token *field, bool isWrite, int args);

// Whether what the script returns is of interest: it is a module.
bool noxCheckIsModule(VM *vm);
// The module returns a map with [key], whose value is [value]; [alone] when
// one name is both, `[= area]`. noxCheckReturn ends the list, at [where]:
// [known] if every key was told. What a module that returns in more than
// one place or something else gives out is not known.
void noxCheckExport(VM *vm, const Token *key, CheckVariable value, bool alone);
void noxCheckReturn(VM *vm, bool known, const Token *where);

// A function or class is declared, as the global in [slot] or (-1) a local:
// the class [klass], or (-1) a function with [arity] parameters, the last
// [defaults] of which a call may leave out. Gives the number the check
// knows it by. noxCheckAssigned says such a local is given something else.
int noxCheckFunction(VM *vm, int slot, int klass, int arity, int defaults);
void noxCheckAssigned(VM *vm, int function);
// A call of [variable] by [name]. One of a function or class no one changes
// with a number of arguments it does not take is reported, as are those of
// a module's functions (noxCheckMember) and of a class's (noxCheckSelf).
void noxCheckCall(VM *vm, const Token *name, CheckVariable variable, int args);
// A call `value->name(...)`. One of a name nothing in the program has is
// reported: no value is given under it (noxCheckField: a key of a map that
// is written out, a field that is assigned to, a member of a class), nor
// has a built-in type or what the host registered such a function.
void noxCheckArrow(VM *vm, const Token *name);
void noxCheckField(VM *vm, const Token *name);

// A class is declared with [name]: gives the number the check knows it by.
int noxCheckClass(VM *vm, const Token *name);
// What it inherits from, by [name]: a class of the module [module], or with
// NOX_CHECK_SAME_SCRIPT the class [variable] is. NOX_CHECK_UNKNOWN when
// [name], before the dot, is no module. One that is no class is reported.
#define NOX_CHECK_SAME_SCRIPT (-1)
#define NOX_CHECK_UNKNOWN     (-2)
void noxCheckParent(VM *vm, int klass, const Token *name, int module, CheckVariable variable);
// Its function [name] with [arity] parameters, the last [defaults] of which
// a call may leave out, or for [arity]:
#define NOX_CHECK_FIELD    (-1)  // a field with an initial value,
#define NOX_CHECK_REQUIRED (-3)  // or without one.
void noxCheckClassMember(VM *vm, int klass, const Token *name, int arity, int defaults);
// `self.name` in one of its functions; a call with [args] arguments, self
// included, or -1. A name it does not have is reported.
void noxCheckSelf(VM *vm, int klass, const Token *name, int args);

/* Names, for nox_check_names. */

// [name] stands for the local variable declared as [declared], itself if it
// is the declaration. Gives the number noxCheckScopeEnd knows it by (-1
// when no one asked for the names).
int noxCheckName(VM *vm, const Token *name, const Token *declared);
// The variable goes out of scope after the token [last].
void noxCheckScopeEnd(VM *vm, int name, const Token *last);
// The global variable in [slot] is declared as [name], or used.
void noxCheckGlobalDeclared(VM *vm, int slot, const Token *name);
void noxCheckGlobalUse(VM *vm, int slot, const Token *name);
// The variable just declared as [name] is bound to a module by an import;
// [fixed] when its name is the module's too.
void noxCheckBinds(VM *vm, const Token *name, int module, bool fixed);
// The variable just named stands alone in a map, `[= area]`: its name is
// the key as well.
void noxCheckAlone(VM *vm, const Token *name);
// The text [path] of an import names the module.
void noxCheckModuleName(VM *vm, const Token *path, int module);

#endif
