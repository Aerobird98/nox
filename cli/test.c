/* The test runner of the nox command: nox -t. Each file runs as a script
 * in a VM of its own, then the functions its outline (nox_outline) names
 * test... are called one by one, each failure caught as nox_call returns
 * it. What a failure says comes from the VM's error callback, which keeps
 * it while a test runs instead of writing it. */

#include "test.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "nox.h"

// Says a line of the runner's own where the output goes.
static void say(const TestOutput *output, const char *format, ...) {
    char text[1024];
    va_list arguments;
    va_start(arguments, format);
    vsnprintf(text, sizeof(text), format, arguments);
    va_end(arguments);
    output->say(text, output->data);
}

static void sayOut(const char *text, void *data) {
    (void)data;
    fputs(text, stdout);
    fflush(stdout);  // Before what a script prints next.
}

// The error of the test that runs, kept by keepError.
static struct {
    bool keeping;
    char text[4096];
    size_t length;
} failure;

static void keepError(NoxVM *vm, NoxErrorType type, const char *chunk, int line, const char *message) {
    (void)vm;
    char text[1024];
    nox_format_error(text, sizeof(text), type, chunk, line, message);
    if (!failure.keeping) {
        fputs(text, stderr);
        return;
    }
    size_t length = strlen(text);
    if (length > sizeof(failure.text) - 1 - failure.length) {
        length = sizeof(failure.text) - 1 - failure.length;
    }
    memcpy(failure.text + failure.length, text, length);
    failure.length += length;
    failure.text[failure.length] = '\0';
}

// The tests of a file: the top-level functions named test..., in order.
typedef struct {
    const char *source;
    NoxSymbol *tests;
    int count;
    int capacity;
} Tests;

static void collectTest(NoxVM *vm, const NoxSymbol *symbol, int index, void *data) {
    (void)vm, (void)index;
    Tests *tests = (Tests *)data;
    if (symbol->kind != NOX_SYMBOL_FUNCTION || symbol->parent != -1 || symbol->length < 4 ||
        strncmp(tests->source + symbol->offset, "test", 4) != 0) {
        return;
    }
    if (tests->count == tests->capacity) {
        int grown = tests->capacity < 8 ? 8 : tests->capacity * 2;
        NoxSymbol *more = (NoxSymbol *)realloc(tests->tests, sizeof(NoxSymbol) * (size_t)grown);
        if (more == NULL) {
            return;
        }
        tests->tests = more;
        tests->capacity = grown;
    }
    tests->tests[tests->count++] = *symbol;
}

static int lineAt(const char *source, int offset) {
    int line = 1;
    for (int i = 0; i < offset; i++) {
        line += source[i] == '\n';
    }
    return line;
}

// The line of the script [name] where the kept error was raised: the
// innermost line of the trace that is in it, or [otherwise].
static int failedLine(const char *name, int otherwise) {
    char quoted[300];
    snprintf(quoted, sizeof(quoted), "'%s'", name);
    size_t quotedLength = strlen(quoted);
    for (const char *line = failure.text; *line != '\0';) {
        size_t length = strcspn(line, "\n");
        int number;
        if (sscanf(line, "line %d", &number) == 1 && length >= quotedLength &&
            strncmp(line + length - quotedLength, quoted, quotedLength) == 0) {
            return number;
        }
        line += length + (line[length] == '\n');
    }
    return otherwise;
}

// Says the kept error under a failure, each line indented.
static void sayFailure(const TestOutput *output) {
    for (const char *line = failure.text; *line != '\0';) {
        size_t length = strcspn(line, "\n");
        say(output, "    %.*s\n", (int)length, line);
        line += length + (line[length] == '\n');
    }
}

static void startKeeping(void) {
    failure.keeping = true;
    failure.length = 0;
    failure.text[0] = '\0';
}

// Splits FILE:NAME into the file and the name of the one test to run.
static const char *splitName(const char *path, char *file, size_t size) {
    const char *colon = strrchr(path, ':');
    const char *only = NULL;
    if (colon != NULL && colon[1] != '\0' && colon != path) {
        only = colon + 1;
        for (const char *c = only; *c != '\0'; c++) {
            if (!(*c == '_' || (*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || (*c >= '0' && *c <= '9'))) {
                only = NULL;  // A drive, as in C:\tests.
                break;
            }
        }
    }
    size_t length = only != NULL ? (size_t)(colon - path) : strlen(path);
    if (length >= size) {
        length = size - 1;
    }
    memcpy(file, path, length);
    file[length] = '\0';
    return only;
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

// Runs the tests of one file; counts them in [passed] and [failed].
static int testFile(const TestRunner *runner, const TestOutput *output, const char *path, int *passed, int *failed) {
    char file[NOX_PATH_MAX];
    const char *only = splitName(path, file, sizeof(file));
    char *source = tryReadFile(file);
    if (source == NULL) {
        fprintf(stderr, "Could not open file '%s'.\n", file);
        return 74;  // EX_IOERR
    }
    NoxVM *vm = runner->open(file, output->write, keepError, runner->data);
    if (vm == NULL) {
        free(source);
        fprintf(stderr, "Not enough memory to create the VM.\n");
        return 70;  // EX_SOFTWARE
    }
    if (output->debug != NULL) {
        nox_debug_attach(vm, output->debug);
    }
    char name[256];
    scriptName(file, name, sizeof(name));

    int status = 0;
    startKeeping();
    NoxResult result = nox_load(vm, name, source);
    if (result == NOX_OK) {
        result = nox_call(vm, 0);
    }
    failure.keeping = false;
    if (result != NOX_OK) {
        say(output, "FAIL %s:%d\n", file, failedLine(name, 1));
        sayFailure(output);
        (*failed)++;
        status = result == NOX_SYNTAX_ERROR ? 65 : 70;
    } else {
        nox_set_top(vm, 0);
        Tests tests = {source, NULL, 0, 0};
        nox_outline(vm, source, collectTest, &tests);
        bool found = false;
        for (int i = 0; i < tests.count; i++) {
            const NoxSymbol *test = &tests.tests[i];
            char testName[256];
            snprintf(testName, sizeof(testName), "%.*s", test->length, source + test->offset);
            if (only != NULL && strcmp(only, testName) != 0) {
                continue;
            }
            found = true;
            int line = lineAt(source, test->offset);
            startKeeping();
            nox_get_global(vm, testName);
            result = nox_call(vm, 0);
            failure.keeping = false;
            nox_set_top(vm, 0);
            if (result == NOX_OK) {
                say(output, "ok   %s:%d %s\n", file, line, testName);
                (*passed)++;
            } else {
                say(output, "FAIL %s:%d %s\n", file, failedLine(name, line), testName);
                sayFailure(output);
                (*failed)++;
                status = 70;  // EX_SOFTWARE
            }
        }
        if (only != NULL && !found) {
            say(output, "FAIL %s: no test %s\n", file, only);
            (*failed)++;
            status = 70;
        }
        free(tests.tests);
    }
    runner->close(vm, runner->data);
    free(source);
    return status;
}

int runTests(const TestRunner *runner, const TestOutput *output, const char *const *paths, int count) {
    static const TestRunner own = {openVM, closeVM, NULL};
    static const TestOutput standard = {sayOut, NULL, NULL, NULL};
    if (output == NULL) {
        output = &standard;
    }
    int status = 0, passed = 0, failed = 0;
    for (int i = 0; i < count; i++) {
        int fileStatus = testFile(runner != NULL ? runner : &own, output, paths[i], &passed, &failed);
        if (status == 0) {
            status = fileStatus;
        }
    }
    say(output, "%d passed, %d failed\n", passed, failed);
    return status;
}
