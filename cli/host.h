/* What the nox command gives scripts: the files of their modules and the
   libraries. Shared by running them (main.c) and by the language server
   (lsp.c), so a script is checked against what it will run with. */

#ifndef nox_cli_host_h
#define nox_cli_host_h

#include <stdbool.h>
#include <stddef.h>

#include "nox.h"

#define NOX_PATH_MAX 4352  // A folder (4096) and a module name (256).

// Reads a whole file into a string to free, or returns NULL if it cannot be
// opened. Running out of memory or a failed read ends the program.
char *tryReadFile(const char *path);

// The folder of [path], with its last slash (or "" for none), into [out].
void folderOf(const char *path, char *out, size_t size);

// The file of the module [name] for scripts in [folder]: `a.b` is
// folder + "a/b.nox". False if it would not fit.
bool modulePath(const char *folder, const char *name, char *out, size_t size);

// The script's name in error messages: its file name without the folder
// and the extension, the way a module is named by `import`.
void scriptName(const char *path, char *name, size_t size);

// Opens what scripts of the nox command have: the standard libraries, and
// io and os (the command is the user's own: scripts get files and
// commands).
void openLibraries(NoxVM *vm);

#endif
