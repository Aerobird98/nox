// Runs scripts for the differential tests (tools/differential.py): each in
// a fresh VM with the limits of the fuzz target, writing what it prints,
// its errors and how it ended to the standard output. Nox built in
// different ways (NaN boxing or not, 32 or 64 bits, with or without the
// compiler's optimizations) must write the same for every script.
//
//     run-nox FILE...
//
// For each file: a line "=== FILE", what the script printed, a line for
// each error ("!syntax LINE: ...", "!error ...", "!trace ...") and
// "!end ok", "!end syntax" or "!end runtime".

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nox.h"

static void writeOutput(NoxVM *vm, const char *text) {
    (void)vm;
    fputs(text, stdout);
}

static void writeError(NoxVM *vm, NoxErrorType type, const char *chunk, int line, const char *message) {
    (void)vm;
    (void)chunk;
    switch (type) {
        case NOX_ERROR_SYNTAX: printf("!syntax %d: %s\n", line, message); break;
        case NOX_ERROR_RUNTIME: printf("!error %s\n", message); break;
        case NOX_ERROR_TRACE: printf("!trace %s\n", message); break;
        case NOX_ERROR_WARNING: printf("!warning %d: %s\n", line, message); break;
    }
}

static char *readFile(const char *path) {
    FILE *file = fopen(path, "rb");
    if (file == NULL) return NULL;
    size_t capacity = 4096, size = 0;
    char *text = (char *)malloc(capacity);
    for (;;) {
        if (text == NULL) exit(2);
        size_t count = fread(text + size, 1, capacity - size - 1, file);
        size += count;
        if (count == 0) break;
        if (size == capacity - 1) {
            capacity *= 2;
            text = (char *)realloc(text, capacity);
        }
    }
    fclose(file);
    text[size] = '\0';
    return text;
}

int main(int argc, char **argv) {
    // read() must not wait for a keyboard.
    if (freopen("/dev/null", "r", stdin) == NULL) fclose(stdin);

    for (int i = 1; i < argc; i++) {
        char *source = readFile(argv[i]);
        printf("=== %s\n", argv[i]);
        if (source == NULL) {
            printf("!end unreadable\n");
            continue;
        }

        NoxConfig config;
        nox_init_config(&config);
        config.write = writeOutput;
        config.error = writeError;
        config.maxHeap = 8 * 1024 * 1024;
        NoxVM *vm = nox_new(&config);
        if (vm == NULL) return 2;
        nox_open_libs(vm);
        nox_set_step_limit(vm, 100000);

        NoxResult result = nox_load(vm, "script", source);
        if (result == NOX_OK) result = nox_call(vm, 0);
        fflush(stdout);
        printf("!end %s\n", result == NOX_OK ? "ok" : result == NOX_SYNTAX_ERROR ? "syntax" : "runtime");
        nox_free(vm);
        free(source);
    }
    return 0;
}
