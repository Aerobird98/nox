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
    // Whether the application calls runConsole between its frames, so
    // that what is typed in the editor's console runs while the script
    // runs, not only while it is stopped.
    bool console;
    // Goes back a step of the program for the editor's Step Back (a game:
    // to before the player's last action, played again from its start or a
    // copy), called by runConsole between frames; the program calls
    // debug.break() where it has arrived, and the debugger stops there,
    // passing over its breakpoints on the way. False if it cannot go back
    // (the script then runs on). NULL: no Step Back.
    bool (*back)(void *data);
} DapRunner;

// Serves one editor's debugging session until it disconnects; gives the
// code the command ends with. A NULL [runner] runs the script as the nox
// command does.
int runDebugAdapter(const DapRunner *runner);

// Runs what was typed in the editor's console while the script ran, in
// [vm], at a point where the application may run code there (between two
// frames of a game): each line in the globals of the scripts, as a script
// of its own; a line that ends with ';' or '}' is statements, any other an
// expression whose value is said in the console. Errors are reported by
// the VM's error callback. Serves the editor's other requests too; false
// once the editor has disconnected, when the application should end (the
// script may be idle between frames, where the debugger cannot stop it).
// It also goes back a step when the editor asked to (DapRunner.back).
// Does nothing outside a debugging session.
bool runConsole(NoxVM *vm);

#endif
