/* The nox command line interpreter: runs a script file or starts a REPL. */

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nox.h"

// Reads a whole file, or returns NULL if it cannot be opened.
static char *tryReadFile(const char *path) {
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        return NULL;
    }

    // Read in pieces and grow: the size of a pipe or a device cannot be
    // asked for in advance.
    size_t capacity = 4096;
    size_t length = 0;
    char *buffer = (char *)malloc(capacity);
    while (buffer != NULL) {
        length += fread(buffer + length, sizeof(char), capacity - length - 1, file);
        if (length < capacity - 1) {
            break;
        }
        capacity *= 2;
        char *grown = (char *)realloc(buffer, capacity);
        if (grown == NULL) {
            free(buffer);
        }
        buffer = grown;
    }
    if (buffer == NULL) {
        fprintf(stderr, "Not enough memory to read file '%s'.\n", path);
        exit(74);  // EX_IOERR
    }
    if (ferror(file)) {
        fprintf(stderr, "Could not read file '%s'.\n", path);
        exit(74);  // EX_IOERR
    }

    buffer[length] = '\0';

    fclose(file);
    return buffer;
}

static char *readFile(const char *path) {
    char *source = tryReadFile(path);
    if (source == NULL) {
        fprintf(stderr, "Could not open file '%s'.\n", path);
        exit(74);  // EX_IOERR
    }
    return source;
}

// Modules are looked up next to the main script (or in the current directory
// for the REPL): `import name;` loads `name.nox` from there.
static char moduleDirectory[4096] = "";

static void setModuleDirectory(const char *scriptPath) {
    const char *slash = strrchr(scriptPath, '/');
    const char *backslash = strrchr(scriptPath, '\\');
    if (backslash != NULL && (slash == NULL || backslash > slash)) {
        slash = backslash;
    }

    size_t length = slash != NULL ? (size_t)(slash - scriptPath + 1) : 0;
    if (length >= sizeof(moduleDirectory)) {
        length = 0;
    }
    memcpy(moduleDirectory, scriptPath, length);
    moduleDirectory[length] = '\0';
}

static bool loadModule(NoxVM *vm, const char *name) {
    char path[4096 + 256];
    snprintf(path, sizeof(path), "%s%s.nox", moduleDirectory, name);

    char *source = tryReadFile(path);
    if (source == NULL) {
        return false;
    }

    nox_push_string(vm, source);
    free(source);
    return true;
}

// The script's name in error messages: its file name without the directory
// and the extension, the way a module is named by `import`.
static void scriptName(const char *path, char *name, size_t size) {
    const char *start = path;
    for (const char *c = path; *c != '\0'; c++) {
        if (*c == '/' || *c == '\\') {
            start = c + 1;
        }
    }
    size_t length = strlen(start);
    if (length > 4 && strcmp(start + length - 4, ".nox") == 0) {
        length -= 4;
    }
    if (length == 0 || length >= size) {
        snprintf(name, size, "script");
        return;
    }
    memcpy(name, start, length);
    name[length] = '\0';
}

static NoxResult runFile(NoxVM *vm, const char *path) {
    char *source = readFile(path);
    char name[256];
    scriptName(path, name, sizeof(name));
    NoxResult result = nox_eval(vm, name, source);
    free(source);

    return result;
}

/* The REPL */

// While the REPL is only trying out whether its input compiles, syntax
// errors are kept here instead of being reported.
static struct {
    NoxErrorFn report;   // The default error callback.
    bool quiet;
    bool incomplete;     // The first syntax error was at the end of the input.
    int count;
    char messages[2048];
    size_t length;
} replErrors;

static bool endsWith(const char *text, const char *suffix) {
    size_t length = strlen(text);
    size_t suffixLength = strlen(suffix);
    return length >= suffixLength && strcmp(text + length - suffixLength, suffix) == 0;
}

static void replError(NoxVM *vm, NoxErrorType type, const char *chunk, int line, const char *message) {
    if (type != NOX_ERROR_SYNTAX || !replErrors.quiet) {
        replErrors.report(vm, type, chunk, line, message);
        return;
    }

    // Input that stops in the middle of something fails where it ends, or
    // inside a string or comment that is still open.
    if (replErrors.count++ == 0) {
        replErrors.incomplete = endsWith(message, " near end.") || strcmp(message, "Unterminated string.") == 0 ||
                                strcmp(message, "Unterminated block comment.") == 0;
    }

    if (replErrors.length < sizeof(replErrors.messages)) {
        int written = snprintf(replErrors.messages + replErrors.length, sizeof(replErrors.messages) - replErrors.length,
                               "line %d: %s\n", line, message);
        if (written > 0) {
            replErrors.length += (size_t)written;
        }
    }
}

// Compiles [source] and pushes the function, keeping syntax errors quiet.
static bool tryLoad(NoxVM *vm, const char *source) {
    replErrors.quiet = true;
    replErrors.incomplete = false;
    replErrors.count = 0;
    replErrors.length = 0;
    replErrors.messages[0] = '\0';

    NoxResult result = nox_load(vm, "repl", source);

    replErrors.quiet = false;
    return result == NOX_OK;
}

// Appends a line of any length from stdin to [buffer], growing it as needed.
// Returns false at the end of the input.
static bool readLine(char **buffer, size_t *length, size_t *capacity) {
    bool readAny = false;

    for (;;) {
        if (*capacity - *length < 256) {
            *capacity = *capacity == 0 ? 1024 : *capacity * 2;
            *buffer = (char *)realloc(*buffer, *capacity);
            if (*buffer == NULL) {
                fprintf(stderr, "Not enough memory to read the input.\n");
                exit(74);  // EX_IOERR
            }
        }

        if (!fgets(*buffer + *length, (int)(*capacity - *length), stdin)) {
            (*buffer)[*length] = '\0';
            return readAny;
        }

        readAny = true;
        *length += strlen(*buffer + *length);

        if (*length > 0 && (*buffer)[*length - 1] == '\n') {
            return true;
        }
    }
}

static bool isBlank(const char *text) {
    for (; *text != '\0'; text++) {
        if (*text != ' ' && *text != '\t' && *text != '\r' && *text != '\n') {
            return false;
        }
    }
    return true;
}

// Runs the function nox_load pushed. With [echo], prints what it returned
// unless that is nil.
static void runLoaded(NoxVM *vm, bool echo) {
    if (nox_call(vm, 0) != NOX_OK) {
        return;
    }

    if (echo && !nox_is_nil(vm, -1)) {
        // Strings are shown as print shows them inside a list: quoted.
        nox_new_list(vm);
        nox_push_value(vm, -2);
        nox_append(vm, -2);
        size_t length;
        const char *text = nox_stringify(vm, -1, &length);
        printf("%.*s\n", (int)(length - 2), text + 1);
        nox_pop(vm, 2);
    }

    nox_pop(vm, 1);
}

// Reads and runs input until it ends. Input that is not finished yet, such
// as an open block, continues on the next line; an empty line gives up on it
// and shows the error. An expression typed without its semicolon is
// evaluated and its value printed.
static NoxResult repl(NoxVM *vm) {
    char *input = NULL;
    size_t length = 0;
    size_t capacity = 0;
    char *wrapped = NULL;

    for (;;) {
        printf(length == 0 ? "x> " : ".. ");
        fflush(stdout);

        size_t lineStart = length;
        if (!readLine(&input, &length, &capacity)) {
            printf("\n");
            break;
        }

        bool emptyLine = isBlank(input + lineStart);
        if (emptyLine && lineStart == 0) {
            length = 0;
            continue;
        }

        // An expression? Then it compiles as the operand of a return.
        wrapped = (char *)realloc(wrapped, length + 16);
        if (wrapped == NULL) {
            fprintf(stderr, "Not enough memory to read the input.\n");
            exit(74);  // EX_IOERR
        }
        snprintf(wrapped, length + 16, "return %s\n;", input);

        if (tryLoad(vm, wrapped)) {
            runLoaded(vm, true);
        } else if (tryLoad(vm, input)) {
            runLoaded(vm, false);
        } else if (replErrors.incomplete && !emptyLine) {
            continue;  // Read more of it.
        } else {
            fputs(replErrors.messages, stderr);
        }

        length = 0;
    }

    free(input);
    free(wrapped);
    return NOX_OK;
}

int main(int argc, const char *argv[]) {
    if (argc > 2) {
        fprintf(stderr, "Usage: %s [script]\n", argv[0]);
        return 64;  // EX_USAGE
    }

    NoxConfig config;
    nox_init_config(&config);
    config.load = loadModule;
    if (argc == 1) {
        replErrors.report = config.error;
        config.error = replError;
    }

    NoxVM *vm = nox_new(&config);
    if (vm == NULL) {
        fprintf(stderr, "Not enough memory to create the VM.\n");
        return 70;  // EX_SOFTWARE
    }

    nox_open_libs(vm);

    NoxResult result = NOX_OK;

    if (argc == 1) {
        printf("%s %s Copyright (c) 2020-2026 Aerobird98\n", argv[0], NOX_VERSION_STRING);
        result = repl(vm);
    } else {
        setModuleDirectory(argv[1]);
        result = runFile(vm, argv[1]);
    }

    nox_free(vm);

    switch (result) {
        case NOX_SYNTAX_ERROR:
            return 65;  // EX_DATAERR
        case NOX_RUNTIME_ERROR:
            return 70;  // EX_SOFTWARE
        default:
            return 0;  // EX_OK
    }
}
