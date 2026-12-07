/* The nox command line interpreter: runs a script file or starts a REPL. */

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

    fseek(file, 0L, SEEK_END);
    size_t fileSize = ftell(file);
    rewind(file);

    char *buffer = (char *)malloc(fileSize + 1);
    if (buffer == NULL) {
        fprintf(stderr, "Not enough memory to read file '%s'.\n", path);
        exit(74);  // EX_IOERR
    }

    size_t bytesRead = fread(buffer, sizeof(char), fileSize, file);
    if (bytesRead < fileSize) {
        fprintf(stderr, "Could not read file '%s'.\n", path);
        exit(74);  // EX_IOERR
    }

    buffer[bytesRead] = '\0';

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

static NoxResult runFile(NoxVM *vm, const char *path) {
    char *source = readFile(path);
    NoxResult result = nox_eval(vm, "script", source);
    free(source);

    return result;
}

static NoxResult repl(NoxVM *vm) {
    char line[1024];

    for (;;) {
        printf("x> ");

        if (!fgets(line, sizeof(line), stdin)) {
            printf("\n");
            break;
        }

        nox_eval(vm, "repl", line);
    }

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

    NoxVM *vm = nox_new(&config);
    if (vm == NULL) {
        fprintf(stderr, "Not enough memory to create the VM.\n");
        return 70;  // EX_SOFTWARE
    }

    nox_open_base(vm);

    NoxResult result = NOX_OK;

    if (argc == 1) {
        printf("%s %s Copyright (c) 2020-2023 Aerobird98\n", argv[0], NOX_VERSION_STRING);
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
