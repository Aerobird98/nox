/* The reducer of the nox command: nox --reduce. A failure is the first
 * error a run reports: a syntax error or the error that ended it, told
 * apart by its kind and message, not its line, which reducing moves. */

#include "reducer.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "nox.h"

// A try runs at most this many steps and keeps at most this much memory,
// so taking a line out cannot make it run away.
#define REDUCE_STEPS 20000000L
#define REDUCE_HEAP  ((size_t)512 << 20)

typedef struct {
    char text[1024];  // The failure, "" before any error.
} Failure;

typedef struct {
    const char *name;
    const char *const *arguments;
    int count;
    Failure wanted;
    long tries;
} Reduction;

static void quiet(NoxVM *vm, const char *text) { (void)vm, (void)text; }

static void noteFailure(NoxVM *vm, NoxErrorType type, const char *chunk, int line, const char *message) {
    (void)line;
    Failure *failure = (Failure *)nox_get_userdata(vm);
    if (failure->text[0] == '\0' && (type == NOX_ERROR_SYNTAX || type == NOX_ERROR_RUNTIME)) {
        snprintf(failure->text, sizeof(failure->text), "%s (%s): %s", type == NOX_ERROR_SYNTAX ? "syntax error" : "error",
                 type == NOX_ERROR_RUNTIME && chunk != NULL ? chunk : "compile", message);
    }
}

// Runs [source] as the script and puts how it failed into [failure].
static void run(Reduction *reduction, const char *source, Failure *failure) {
    failure->text[0] = '\0';
    NoxConfig config;
    nox_init_config(&config);
    config.write = quiet;
    config.error = noteFailure;
    config.load = loadModule;
    config.userData = failure;
    config.maxHeap = REDUCE_HEAP;
    NoxVM *vm = nox_new(&config);
    if (vm == NULL) {
        return;
    }
    openLibraries(vm);
    setArguments(vm, reduction->count, (const char **)reduction->arguments);
    nox_set_step_limit(vm, REDUCE_STEPS);
    runSource(vm, reduction->name, source);
    nox_free(vm);
    reduction->tries++;
}

static bool failsTheSame(const char *source, void *data) {
    Reduction *reduction = (Reduction *)data;
    Failure failure;
    run(reduction, source, &failure);
    return strcmp(failure.text, reduction->wanted.text) == 0;
}

int reduceFile(const char *path, const char *const *arguments, int count) {
    char *source = readFile(path);
    char name[256];
    scriptName(path, name, sizeof(name));
    setModuleDirectory(path);
    Reduction reduction = {name, arguments, count, {""}, 0};
    run(&reduction, source, &reduction.wanted);
    if (reduction.wanted.text[0] == '\0') {
        fprintf(stderr, "%s does not fail: nothing to reduce.\n", path);
        free(source);
        return 1;
    }
    fprintf(stderr, "Reducing %s, which ends with %s\n", path, reduction.wanted.text);

    NoxConfig config;
    nox_init_config(&config);
    NoxVM *vm = nox_new(&config);
    if (vm == NULL) {
        fprintf(stderr, "Not enough memory to create the VM.\n");
        free(source);
        return 70;
    }
    int status = 0;
    if (!nox_reduce(vm, source, failsTheSame, &reduction)) {
        fprintf(stderr, "%s fails only now and then: it cannot be reduced.\n", path);
        status = 1;
    } else {
        const char *reduced = nox_to_string(vm, -1, NULL);
        if (nox_format(vm, reduced) && failsTheSame(nox_to_string(vm, -1, NULL), &reduction)) {
            reduced = nox_to_string(vm, -1, NULL);  // Formatted, where that still fails the same.
        }
        size_t length = strlen(path);
        size_t stem = length >= 4 && strcmp(path + length - 4, ".nox") == 0 ? length - 4 : length;
        char *out = formatText("%.*s.reduced.nox", (int)stem, path);
        if (writeFile(out, reduced, strlen(reduced))) {
            fprintf(stderr, "%ld tries: %zu of %zu bytes left, written to %s.\n", reduction.tries, strlen(reduced), strlen(source), out);
        } else {
            status = 74;  // EX_IOERR
        }
        free(out);
    }
    nox_free(vm);
    free(source);
    return status;
}
