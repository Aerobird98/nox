#ifndef nox_compiler_h
#define nox_compiler_h

#include "common.h"
#include "object.h"

typedef struct sCompiler Compiler;

/* Compile [source] into a top-level function. Returns NULL on syntax error.
   The top level of a module is a scope of its own: its variables and
   functions are its locals, not globals. */
ObjFunction *noxCompile(VM *vm, const char *identifier, const char *source, bool isModule);

/* Mark the functions currently being compiled, so the GC keeps them. */
void noxMarkCompilerRoots(VM *vm);

#endif
