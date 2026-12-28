/* The test runner of the nox command: nox -t. Each file runs as a script
 * in a VM of its own, then the functions its outline (nox_outline) names
 * test... are called one by one, each failure caught as nox_call returns
 * it. What a failure says comes from the VM's error callback, which keeps
 * it while a test runs instead of writing it. */

#include "test.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "nox.h"

// A run of the tests: what it runs with, and how it went.
typedef struct {
    const TestRunner *runner;
    const TestOutput *output;
    int passed;
    int failed;
    int status;  // What it ends with: what the first thing to go wrong gives.
} Run;

static void endWith(Run *run, int status) {
    if (run->status == 0) {
        run->status = status;
    }
}

// Says a line of the runner's own, which it frees, where the output goes.
static void say(const Run *run, char *line) {
    run->output->say(line, run->output->data);
    free(line);
}

static void sayOut(const char *text, void *data) {
    (void)data;
    fputs(text, stdout);
    fflush(stdout);  // Before what a script prints next.
}

// The error of the script or test that runs, kept by keepError.
static struct {
    bool keeping;
    char *text;
} failure;

static void keepError(NoxVM *vm, NoxErrorType type, const char *chunk, int line, const char *message) {
    (void)vm;
    char text[1024];
    nox_format_error(text, sizeof(text), type, chunk, line, message);
    if (failure.keeping) {
        appendText(&failure.text, "%s", text);
    } else {
        fputs(text, stderr);
    }
}

static void startKeeping(void) {
    free(failure.text);
    failure.text = copyText("", 0);
    failure.keeping = true;
}

// The line of the script [name] where the kept error was raised: the
// innermost line of the trace that is in it, or [otherwise].
static int failedLine(const char *name, int otherwise) {
    char *quoted = formatText("'%s'\n", name);
    size_t size = strlen(quoted);
    int found = otherwise;
    for (const char *line = failure.text, *end; (end = strchr(line, '\n')) != NULL; line = end + 1) {
        int number;
        if (sscanf(line, "line %d", &number) == 1 && (size_t)(end + 1 - line) >= size && strncmp(end + 1 - size, quoted, size) == 0) {
            found = number;
            break;
        }
    }
    free(quoted);
    return found;
}

// Says that the script [name] of [file], or a [test] of it (NULL: the
// script itself), failed, and the kept error under it, indented.
static void tellFailure(Run *run, const char *file, const char *name, int line, const char *test) {
    say(run, formatText("FAIL %s:%d%s%s\n", file, failedLine(name, line), test != NULL ? " " : "", test != NULL ? test : ""));
    for (const char *text = failure.text; *text != '\0';) {
        int length = (int)strcspn(text, "\n");
        say(run, formatText("    %.*s\n", length, text));
        text += length + (text[length] == '\n');
    }
    run->failed++;
}

// The tests of a file: the top-level functions named test..., in order.
typedef struct {
    const char *source;
    LIST(NoxSymbol) functions;
} Tests;

static void collectTest(NoxVM *vm, const NoxSymbol *symbol, int index, void *data) {
    (void)vm, (void)index;
    Tests *tests = (Tests *)data;
    if (symbol->kind == NOX_SYMBOL_FUNCTION && symbol->parent == -1 && symbol->length >= 4 &&
        strncmp(tests->source + symbol->offset, "test", 4) == 0) {
        *ADD(NoxSymbol, tests->functions) = *symbol;
    }
}

static int lineAt(const char *source, int offset) {
    int line = 1;
    for (int i = 0; i < offset; i++) {
        line += source[i] == '\n';
    }
    return line;
}

// Calls the tests of the script [name] of [file], which has run in [vm]:
// all, or [only] one.
static void callTests(Run *run, NoxVM *vm, const char *file, const char *name, const char *source, const char *only) {
    Tests tests = {source, {0, 0, NULL}};
    nox_outline(vm, source, collectTest, &tests);
    bool found = false;
    for (int i = 0; i < tests.functions.count; i++) {
        const NoxSymbol *symbol = &tests.functions.values[i];
        char *test = copyText(source + symbol->offset, (size_t)symbol->length);
        if (only == NULL || strcmp(only, test) == 0) {
            int line = lineAt(source, symbol->offset);
            found = true;
            startKeeping();
            nox_get_global(vm, test);
            NoxResult result = nox_call(vm, 0);
            failure.keeping = false;
            nox_set_top(vm, 0);
            if (result == NOX_OK) {
                say(run, formatText("ok   %s:%d %s\n", file, line, test));
                run->passed++;
            } else {
                tellFailure(run, file, name, line, test);
                endWith(run, 70);  // EX_SOFTWARE
            }
        }
        free(test);
    }
    if (only != NULL && !found) {
        say(run, formatText("FAIL %s: no test %s\n", file, only));
        run->failed++;
        endWith(run, 70);
    }
    free(tests.functions.values);
}

// Runs the script of [file] and its tests: all, or [only] one.
static void testFile(Run *run, const char *file, const char *only) {
    char *source = tryReadFile(file);
    if (source == NULL) {
        fprintf(stderr, "Could not open file '%s'.\n", file);
        endWith(run, 74);  // EX_IOERR
        return;
    }
    NoxVM *vm = run->runner->open(file, run->output->write, keepError, run->runner->data);
    if (vm == NULL) {
        fprintf(stderr, "Not enough memory to create the VM.\n");
        endWith(run, 70);
        free(source);
        return;
    }
    if (run->output->debug != NULL) {
        nox_debug_attach(vm, run->output->debug);
    }
    char name[256];
    scriptName(file, name, sizeof(name));
    startKeeping();
    NoxResult result = nox_load(vm, name, source);
    if (result == NOX_OK) {
        result = nox_call(vm, 0);
    }
    failure.keeping = false;
    nox_set_top(vm, 0);
    if (result == NOX_OK) {
        callTests(run, vm, file, name, source, only);
    } else {
        tellFailure(run, file, name, 1, NULL);
        endWith(run, result == NOX_SYNTAX_ERROR ? 65 : 70);  // EX_DATAERR
    }
    run->runner->close(vm, run->runner->data);
    free(source);
}

// The nox command's VMs: the libraries, and modules beside the file.
static NoxVM *openVM(const char *file, NoxWriteFn write, NoxErrorFn error, void *data) {
    (void)data;
    NoxConfig config;
    nox_init_config(&config);
    config.load = loadModule;
    config.error = error;
    if (write != NULL) {
        config.write = write;
    }
    NoxVM *vm = nox_new(&config);
    if (vm != NULL) {
        openLibraries(vm);
        setArguments(vm, 0, NULL);
        setModuleDirectory(file);
    }
    return vm;
}

static void closeVM(NoxVM *vm, void *data) {
    (void)data;
    nox_free(vm);
}

int runTests(const TestRunner *runner, const TestOutput *output, const char *const *paths, int count) {
    static const TestRunner own = {openVM, closeVM, NULL};
    static const TestOutput standard = {sayOut, NULL, NULL, NULL};
    Run run = {runner != NULL ? runner : &own, output != NULL ? output : &standard, 0, 0, 0};
    for (int i = 0; i < count; i++) {
        // FILE, or FILE:NAME for one test. (What follows the colon of
        // C:\tests is no name.)
        const char *colon = strrchr(paths[i], ':');
        bool named = colon != NULL && colon != paths[i] && colon[1] != '\0' && colon[1 + nameLength(colon + 1)] == '\0';
        char *file = copyText(paths[i], named ? (size_t)(colon - paths[i]) : strlen(paths[i]));
        testFile(&run, file, named ? colon + 1 : NULL);
        free(file);
    }
    say(&run, formatText("%d passed, %d failed\n", run.passed, run.failed));
    free(failure.text);
    failure.text = NULL;
    return run.status;
}
