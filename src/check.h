#ifndef nox_check_h
#define nox_check_h

#include "common.h"
#include "nox.h"

// What nox_check finds out while the compiler works (see check.c). The VM
// has one only during a check; the compiler tells it things when it does.
typedef struct sCheck Check;

// A name the check keeps, as its own text.
struct sCheckName {
    char *chars;
    int length;
};

// Where in the source of a script something is: its line, and the byte
// offset and length of its text (offset -1 when it has no text there).
typedef struct sCheckPlace {
    int line;
    int offset;
    int length;
} CheckPlace;

// Compiles [source] and every module it imports, running nothing, and
// reports what looks like a mistake. True if there was nothing to report.
// With [nameFn], tells it every name once the check is done (Observer: the
// check is the subject, nox_check_names hands it its observer).
bool noxCheck(VM *vm, const char *name, const char *source, NoxNameFn nameFn, void *nameData);

/* What the compiler tells a check. */

// The script being compiled, where the number of a module is asked for.
#define NOX_CHECK_SAME_SCRIPT (-1)

// Reports a finding in the script or module [unit].
void noxCheckWarn(VM *vm, int unit, CheckPlace place, const char *format, ...);
// The script imports the module [path] at [line]: gives the number the
// check knows the module by. [topLevel] says the import runs as soon as
// the script does, not later in a function; [global] is the slot of the
// global variable it binds, or -1 for a local one.
int noxCheckImport(VM *vm, const char *path, int length, CheckPlace place, bool topLevel, int global);
// Where the check keeps which module the global variable in [slot] was
// bound to by an import: a number of noxCheckImport, or -1.
int *noxCheckGlobalImport(VM *vm, int slot);
// The script reads (or assigns to) [field] of the module [unit].
void noxCheckMember(VM *vm, int unit, const char *field, int length, CheckPlace place, bool isWrite, int args);
// The script uses the global variable in [slot].
void noxCheckGlobalUse(VM *vm, int slot, CheckPlace place);
// Whether what the script being compiled returns is of interest: it is a
// module.
bool noxCheckIsModule(VM *vm);
// The module being compiled returns a map with the key [name] (whose value
// is the variable [value], or NULL for anything else; [alone] when one name
// is both, `[= area]`), and noxCheckReturn ends the list: [known] if every
// key was told. A module that returns in more than one place, or something
// else, is not known.
void noxCheckExport(VM *vm, const char *name, int length, CheckPlace place, const char *value, int valueLength, bool alone);
void noxCheckReturn(VM *vm, bool known, CheckPlace place);

// Classes: a class [name] is declared at [place] in the script being
// compiled; gives the number the check knows it by. What it inherits from,
// named at [place]: the class [name] of the module [unit] or of the same
// script (NOX_CHECK_SAME_SCRIPT), or NOX_CHECK_UNKNOWN when [name], before
// the dot, is no module. Its fields and functions; and `self.name` in one
// of its methods. At the end a parent that is no class is reported, and so
// is a name that neither the class nor what it inherits from has. A member
// is a field or a function taking [arity] parameters, the last [defaults]
// of which a call may leave out; a use
// with [args] is a call (self included), -1 when it is not one.
#define NOX_CHECK_UNKNOWN (-2)
#define NOX_CHECK_FIELD (-1)     // For [arity]: a field with an initial value,
#define NOX_CHECK_REQUIRED (-3)  // or without one.
int noxCheckClass(VM *vm, const char *name, int length, CheckPlace place);
void noxCheckParent(VM *vm, int id, int unit, const char *name, int length, CheckPlace place);
void noxCheckClassMember(VM *vm, int id, const char *name, int length, int arity, int defaults);
void noxCheckSelf(VM *vm, int id, const char *name, int length, CheckPlace place, int args);

// Arrows: the script calls `value->name(...)` at [place]; and it gives
// something a value under [name] (a key of a map written out, a field
// assigned to; the members of the classes are told by noxCheckClassMember).
// At the end a call of a name that nothing of the program has, the
// built-in types and what the host registered included, is reported.
void noxCheckArrow(VM *vm, const char *name, int length, CheckPlace place);
void noxCheckField(VM *vm, const char *name, int length);
// Frees the names noxCheckField told the VM, which outlive a check.
void noxCheckFree(VM *vm);

// Calls: a function or class declared with `fun` or `class` [name], whose
// name is at byte [offset], in the global [slot] or a local (-1), at the
// top level of its script or module ([top]): the class [klass], or (-1) a
// function with [arity] parameters, the last [defaults] of which a call may
// leave out. A call of a variable
// by [name], the global [slot] or the local declared at byte [declared],
// with [args] arguments (-1: not known). A local declared at [declared]
// is assigned to; a global [slot] is declared. At the end a call of a
// function or class no one changes, with another number of arguments than
// it takes, is reported; and so are calls of a module's functions
// (noxCheckMember, its [args]) and of a class's (noxCheckSelf).
void noxCheckFunction(VM *vm, const char *name, int length, int offset, int slot, bool top, int klass, int arity, int defaults);
void noxCheckCall(VM *vm, const char *name, int length, CheckPlace place, int slot, int declared, int args);
void noxCheckLocalAssigned(VM *vm, int declared);
void noxCheckGlobalDeclaration(VM *vm, int slot);

/* Names, for nox_check_names. Each does nothing when no one asked. */

// The name at [place] stands for the variable declared at [declared] in
// the same script: a local variable, or itself if it is the declaration.
// Gives the number noxCheckScopeEnd knows it by (-1 when not kept).
int noxCheckName(VM *vm, CheckPlace place, CheckPlace declared);
// The local variable whose declaration noxCheckName gave [name] goes out
// of scope at byte [offset].
void noxCheckScopeEnd(VM *vm, int name, int offset);
// The global variable in [slot] is declared at [place].
void noxCheckGlobalDeclared(VM *vm, int slot, CheckPlace place);
// The name at [place] stands for the global variable in [slot].
void noxCheckGlobalName(VM *vm, int slot, CheckPlace place);
// The variable just declared at [place] is bound to the module [unit] by
// an import; [fixed] when its name is the module's too.
void noxCheckBinds(VM *vm, CheckPlace place, int unit, bool fixed);
// The variable just named at [place] stands alone in a map, `[= area]`: its
// name is the key as well.
void noxCheckAlone(VM *vm, CheckPlace place);
// The text at [place] names the module [unit]: the path of an import.
void noxCheckModuleName(VM *vm, CheckPlace place, int unit);

#endif
