/* The test runner of the nox command: nox -t. */

#ifndef NOX_CLI_TEST_H
#define NOX_CLI_TEST_H

#include "nox.h"

// What makes the VM a test file runs in. The nox command makes one with
// the libraries and its module loader; an application that embeds Nox (a
// game engine) makes it as it makes those it runs its scripts in, with its
// own modules, and runs the tests with this runner too.
typedef struct TestRunner {
    // A VM to run the script [file] in, its imports found beside it, that
    // reports its errors to [error] and what the script prints to [write]
    // (NULL: as the application's scripts print); NULL if it cannot be
    // made.
    NoxVM *(*open)(const char *file, NoxWriteFn write, NoxErrorFn error, void *data);
    // Done with a VM [open] made.
    void (*close)(NoxVM *vm, void *data);
    void *data;
} TestRunner;

// Where runTests says how the tests went ([say], a piece of text), where
// what the scripts print goes ([write], NULL as the runner's VMs print),
// and the debugger each VM runs under ([debug], or NULL): an editor's,
// to debug a test.
typedef struct TestOutput {
    void (*say)(const char *text, void *data);
    NoxWriteFn write;
    const NoxDebugIO *debug;
    void *data;
} TestOutput;

/* Runs the tests of each file of [paths]: the file runs as a script, then
 * each function its top level declares whose name starts with `test`, in
 * order. A path written FILE:NAME runs only the test NAME of FILE. Prints
 * a line for each test, `ok` or `FAIL`, with the file, line and name, and
 * under a failure its error, indented. Returns 0 when every test passed,
 * 65 for a syntax error, 70 when a test or a script failed. A NULL
 * [runner] makes the VMs as the nox command does; a NULL [output] says
 * it all on standard output, with no debugger. */
int runTests(const TestRunner *runner, const TestOutput *output, const char *const *paths, int count);

#endif
