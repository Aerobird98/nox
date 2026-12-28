/* The REPL of the nox command: input typed at a prompt is run, and the
   value of an expression shown. */

#ifndef nox_cli_repl_h
#define nox_cli_repl_h

#include "nox.h"

// Reads and runs input until it ends, in [vm], whose error callback is
// replError. On a terminal the input is edited with the line editor
// (line.c).
void repl(NoxVM *vm);
void replError(NoxVM *vm, NoxErrorType type, const char *chunk, int line, const char *message);

#endif
