#ifndef nox_compiler_h
#define nox_compiler_h

#include "common.h"
#include "object.h"

typedef struct sCompiler Compiler;

/* Compile [source] into a top-level function. Returns NULL on syntax error. */
ObjFunction *noxCompile(VM *vm, const char *identifier, const char *source);
// Like noxCompile, but the top level is a scope of its own: a module's
// variables and functions are its own locals, not globals.
ObjFunction *noxCompileModule(VM *vm, const char *identifier, const char *source);

/* Mark the functions currently being compiled, so the GC keeps them. */
void noxMarkCompilerRoots(VM *vm);

#endif
