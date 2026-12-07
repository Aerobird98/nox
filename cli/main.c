/* The nox command line interpreter: runs a script file or starts a REPL. */

#include <stdio.h>
#include <stdlib.h>

#include "nox.h"

static char *readFile(const char *path) {
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        fprintf(stderr, "Could not open file '%s'.\n", path);
        exit(74);  // EX_IOERR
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

    NoxVM *vm = nox_new(NULL);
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
