/* nox --dap: a debug adapter for editors, on standard input and output. */

#ifndef nox_cli_dap_h
#define nox_cli_dap_h

#include "nox.h"
#include "test.h"

typedef void (*DapPrintFn)(const char *text, void *data);

// What runs the script being debugged. The nox command runs it in a VM of
// its own; an application that embeds Nox (a game engine) runs it as it
// runs its scripts, and serves the editor with this adapter too.
typedef struct DapRunner {
    // Runs [program] with its [count] [arguments] until it ends, and gives
    // the code it ends with. The debugger is attached with [io]
    // (nox_debug_attach) to each VM the scripts run in, before they are
    // loaded; what a script prints goes to [print] with [printData], as
    // standard output is the editor's. [data] is the runner's own.
    int (*run)(const char *program, char **arguments, int count, const NoxDebugIO *io, DapPrintFn print,
               void *printData, void *data);
    void *data;
    // What makes the VMs of a test debugged from the editor (a launch
    // with "test": the name of a test of the program); NULL: the nox
    // command's.
    const TestRunner *tests;
} DapRunner;

// Serves one editor's debugging session until it disconnects; gives the
// code the command ends with. A NULL [runner] runs the script as the nox
// command does.
int runDebugAdapter(const DapRunner *runner);

#endif
