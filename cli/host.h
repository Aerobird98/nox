/* What the parts of the nox command share. First what it gives scripts, the
   files of their modules and the libraries: the language server (lsp.c) and
   the debug adapter (dap.c) check and debug a script with what it runs with.
   Then memory that is always there, for lists and texts. */

#ifndef nox_cli_host_h
#define nox_cli_host_h

#include <stdbool.h>
#include <stddef.h>

#include "nox.h"

#define NOX_PATH_MAX 4352  // A folder (4096) and a module name (256).

// Reads a whole file into a string to free, or returns NULL if it cannot be
// opened. Running out of memory or a failed read ends the program; for
// readFile, a file that cannot be opened does too.
char *tryReadFile(const char *path);
char *readFile(const char *path);
bool fileExists(const char *path);
// Writes a whole file; false, and said on standard error, if it could not.
bool writeFile(const char *path, const char *text, size_t length);

// Whether standard input has something to read, waiting at most
// [milliseconds] for it (bytes, not lines: it may still block a while).
bool inputWaiting(int milliseconds);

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

// Modules are looked up next to the main script (or in the current folder
// for code given on the command line): setModuleDirectory names that
// script, and loadModule is the config's load function that reads them.
void setModuleDirectory(const char *scriptPath);
bool loadModule(NoxVM *vm, const char *name);
// That folder, with its last slash, and the file of the module [name] in it.
const char *moduleFolder(void);
bool moduleFile(const char *name, char *out, size_t size);
// The file of [module] in the program whose main script is [mainPath],
// named [mainName] by errors: the script itself or a module of its folder.
bool programFile(const char *module, const char *mainName, const char *mainPath, char *out, size_t size);

// Compiles what was typed in a console as the script [name] and pushes the
// function. The last semicolon may be left out: an expression without it is
// compiled as the operand of a return, and sets [echo]: its value is to be
// shown. [trying] is true while a mistake is none yet, as the text is still
// to be read another way.
bool loadTyped(NoxVM *vm, const char *name, const char *text, bool *echo, bool *trying);

// Loads and runs [source] as the script [name]: what the command ends
// with, the number the script returned from its top level (0 without one,
// 1 out of 0 to 255), or 65 for a syntax error and 70 for an error while
// running.
int runSource(NoxVM *vm, const char *name, const char *source);

// Puts the arguments that follow the script into os.args.
void setArguments(NoxVM *vm, int count, const char *arguments[]);

/* Memory, which the command cannot go on without: running out ends it. */

// As realloc, but never NULL.
void *reallocate(void *block, size_t size);

// A list that grows, as the library's own (src/common.h): one that is all
// zeros is empty. ADD gives the address of a new last item, all zeros.
#define LIST(Type)    \
    struct {          \
        int count;    \
        int capacity; \
        Type *values; \
    }
#define ADD(Type, list)                                                                             \
    ((list).values = (Type *)growList((list).values, &(list).capacity, (list).count, sizeof(Type)), \
     &(list).values[(list).count++])
void *growList(void *values, int *capacity, int count, size_t size);

// Texts to free: the first [length] bytes of [text]; what printf would
// write; and that added to *[text] (NULL: none yet).
char *copyText(const char *text, size_t length);
char *formatText(const char *format, ...);
void appendText(char **text, const char *format, ...);

// Whether [c] can stand in a name, and how many such bytes [text] starts
// with.
bool isNameChar(char c);
int nameLength(const char *text);

#endif
