#ifndef nox_check_h
#define nox_check_h

#include "common.h"

// What nox_check finds out while the compiler works (see check.c). The VM
// has one only during a check; the compiler tells it things when it does.
typedef struct sCheck Check;

// Where in the source of a script something is: its line, and the byte
// offset and length of its text (offset -1 when it has no text there).
typedef struct sCheckPlace {
    int line;
    int offset;
    int length;
} CheckPlace;

// Compiles [source] and every module it imports, running nothing, and
// reports what looks like a mistake. True if there was nothing to report.
bool noxCheck(VM *vm, const char *name, const char *source);

/* What the compiler tells a check. */

// Reports a finding in the script being compiled.
void noxCheckWarn(VM *vm, CheckPlace place, const char *format, ...);
// The script imports the module [path] at [line]: gives the number the
// check knows the module by. [topLevel] says the import runs as soon as
// the script does, not later in a function.
int noxCheckImport(VM *vm, const char *path, int length, CheckPlace place, bool topLevel);
// Where the check keeps which module the global variable in [slot] was
// bound to by an import: a number of noxCheckImport, or -1.
int *noxCheckGlobalImport(VM *vm, int slot);
// The script reads (or assigns to) [field] of the module [unit].
void noxCheckMember(VM *vm, int unit, const char *field, int length, CheckPlace place, bool isWrite);
// The script uses the global variable in [slot].
void noxCheckGlobalUse(VM *vm, int slot, CheckPlace place);
// Whether what the script being compiled returns is of interest: it is a
// module.
bool noxCheckIsModule(VM *vm);
// The module being compiled returns a map with the key [name], and
// noxCheckReturn ends the list: [known] if every key was told. A module
// that returns in more than one place, or something else, is not known.
void noxCheckExport(VM *vm, const char *name, int length);
void noxCheckReturn(VM *vm, bool known);

#endif
