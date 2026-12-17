/* The debugger, and the debug module scripts call it with. A host attaches
   it with nox_debug_attach and gives it a way to read the commands of
   whoever debugs (a terminal, an editor); it stops the script at its first
   line, at the breakpoints set, where the script calls debug.break() and
   where an error that no try catches is raised,
   and lets them look at the stack and the variables and walk on a line or
   a function at a time. What it says goes to the host's write function,
   or through nox_print.

   Written on the public API, the hook of nox_set_hook above all, but for
   its state, which hangs on the VM like the profiler's: the hook is called
   at every statement and gets nothing but the VM. */

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "debugger.h"
#include "memory.h"
#include "vm.h"

#define MAX_BREAKPOINTS 64
#define LINE_SIZE       256
#define POLL_LINES      1000  // How often io.poll is asked whether to pause.

// How the script goes on when the debugger lets it.
typedef enum {
    GO_ON,     // Until a breakpoint or debug.break().
    GO_STEP,   // To the next line, wherever it is.
    GO_NEXT,   // To the next line of this function or a caller.
    GO_OUT,    // To the next line of a caller.
} Going;

typedef struct {
    char module[64];
    int line;
} Breakpoint;

struct sDebugger {
    NoxDebugIO io;
    bool debugWas;  // Debug mode before the debugger turned it on.
    Going going;
    int depth;      // The depth GO_NEXT and GO_OUT measure against.
    int level;      // The frame the commands look at: 0 is the innermost.
    char last[LINE_SIZE];  // The last command, which an empty line repeats.
    Breakpoint breakpoints[MAX_BREAKPOINTS];
    int breakpointCount;
    int lines;      // Lines run since io.poll was last asked.
};

static void say(NoxVM *vm, const char *format, ...) {
    char text[512];
    va_list args;
    va_start(args, format);
    vsnprintf(text, sizeof(text), format, args);
    va_end(args);
    const NoxDebugIO *io = &vm->debugger->io;
    if (io->write != NULL) {
        io->write(vm, text, io->data);
    } else {
        nox_print(vm, text);
    }
}

// How many functions are running.
static int depthOf(NoxVM *vm) {
    NoxFrame frame;
    int depth = 0;
    while (nox_get_frame(vm, depth, &frame)) {
        depth++;
    }
    return depth;
}

// A running function in a line of text, as snprintf writes it.
static int describeFrame(char *out, size_t size, const NoxFrame *frame) {
    if (frame->start == 0) {
        return snprintf(out, size, "top level of %s, line %d\n", frame->module, frame->line);
    }
    return snprintf(out, size, "%s (%s:%d), line %d\n", frame->function, frame->module, frame->start, frame->line);
}

static void sayFrame(NoxVM *vm, int level, const NoxFrame *frame) {
    char text[256];
    describeFrame(text, sizeof(text), frame);
    say(vm, "#%d %s", level, text);
}

static void debugHook(NoxVM *vm, int event, int line);

// The hook hears of every line only while it has something to stop at
// there: a script going on with no breakpoints runs at full speed. Errors
// no try catches it always hears of.
static void setHook(NoxVM *vm, Debugger *debugger) {
    bool lines = debugger->going != GO_ON || debugger->breakpointCount > 0 || debugger->io.poll != NULL;
    nox_set_hook(vm, debugHook, NOX_HOOK_ERROR | (lines ? NOX_HOOK_LINE : 0));
}

/* The commands (Command pattern: a table of names, each with its function). */

// Each returns true when the script is to go on. They all take the
// debugger as one that may change, which some do.
typedef bool (*CommandFn)(NoxVM *vm, Debugger *debugger, const char *argument);

static bool goOn(Debugger *debugger, Going going, int depth) {
    debugger->going = going;
    debugger->depth = depth;
    return true;
}

static bool commandContinue(NoxVM *vm, Debugger *debugger, const char *argument) {
    (void)vm, (void)argument;
    return goOn(debugger, GO_ON, 0);
}

static bool commandStep(NoxVM *vm, Debugger *debugger, const char *argument) {
    (void)argument;
    return goOn(debugger, GO_STEP, depthOf(vm));
}

static bool commandNext(NoxVM *vm, Debugger *debugger, const char *argument) {
    (void)argument;
    return goOn(debugger, GO_NEXT, depthOf(vm));
}

static bool commandOut(NoxVM *vm, Debugger *debugger, const char *argument) {
    (void)argument;
    return goOn(debugger, GO_OUT, depthOf(vm));
}

// cppcheck-suppress constParameterCallback
static bool commandWhere(NoxVM *vm, Debugger *debugger, const char *argument) {
    (void)argument;
    NoxFrame frame;
    for (int level = 0; nox_get_frame(vm, level, &frame); level++) {
        say(vm, level == debugger->level ? "> " : "  ");
        sayFrame(vm, level, &frame);
    }
    return false;
}

// frame N: the commands look at the function N calls up from the innermost.
static bool commandFrame(NoxVM *vm, Debugger *debugger, const char *argument) {
    NoxFrame frame;
    int level = *argument != '\0' ? atoi(argument) : debugger->level;
    if (!nox_get_frame(vm, level, &frame)) {
        say(vm, "There is no frame %s.\n", argument);
        return false;
    }
    debugger->level = level;
    sayFrame(vm, level, &frame);
    return false;
}

// cppcheck-suppress constParameterCallback
static bool commandLocals(NoxVM *vm, Debugger *debugger, const char *argument) {
    (void)argument;
    int count = 0;
    for (const char *name; (name = nox_get_local(vm, debugger->level, count)) != NULL; count++) {
        say(vm, "%s = %s\n", name, nox_stringify(vm, -1, NULL));
        nox_pop(vm, 2);  // The value and its string form.
    }
    if (count == 0) {
        say(vm, "No local variables here.\n");
    }
    return false;
}

// print NAME: a local variable of the frame looked at, else a global.
// cppcheck-suppress constParameterCallback
static bool commandPrint(NoxVM *vm, Debugger *debugger, const char *argument) {
    if (*argument == '\0') {
        say(vm, "Print what? Give a name.\n");
        return false;
    }
    for (int index = 0;; index++) {
        const char *name = nox_get_local(vm, debugger->level, index);
        if (name == NULL) {
            break;
        }
        bool found = strcmp(name, argument) == 0;
        if (found) {
            say(vm, "%s = %s\n", name, nox_stringify(vm, -1, NULL));
            nox_pop(vm, 1);
        }
        nox_pop(vm, 1);
        if (found) {
            return false;
        }
    }
    if (nox_get_global(vm, argument) == NOX_TYPE_NIL) {
        say(vm, "No variable '%s' here.\n", argument);
    } else {
        say(vm, "%s = %s\n", argument, nox_stringify(vm, -1, NULL));
        nox_pop(vm, 1);
    }
    nox_pop(vm, 1);
    return false;
}

static void listBreakpoints(NoxVM *vm, Debugger *debugger) {
    if (debugger->breakpointCount == 0) {
        say(vm, "No breakpoints.\n");
    }
    for (int i = 0; i < debugger->breakpointCount; i++) {
        say(vm, "%d: %s:%d\n", i + 1, debugger->breakpoints[i].module, debugger->breakpoints[i].line);
    }
}

// break [MODULE:]LINE: a breakpoint, in the module of the frame looked at
// when none is named; with nothing, the list of them.
static bool commandBreak(NoxVM *vm, Debugger *debugger, const char *argument) {
    if (*argument == '\0') {
        listBreakpoints(vm, debugger);
        return false;
    }
    Breakpoint breakpoint;
    const char *colon = strrchr(argument, ':');
    if (colon != NULL) {
        size_t length = (size_t)(colon - argument);
        if (length >= sizeof(breakpoint.module)) {
            length = sizeof(breakpoint.module) - 1;
        }
        memcpy(breakpoint.module, argument, length);
        breakpoint.module[length] = '\0';
        breakpoint.line = atoi(colon + 1);
    } else {
        NoxFrame frame;
        if (!nox_get_frame(vm, debugger->level, &frame)) {
            return false;
        }
        snprintf(breakpoint.module, sizeof(breakpoint.module), "%s", frame.module);
        breakpoint.line = atoi(argument);
    }
    if (breakpoint.line <= 0) {
        say(vm, "A breakpoint needs a line: break 12, or break module:12.\n");
    } else if (debugger->breakpointCount == MAX_BREAKPOINTS) {
        say(vm, "There can be no more than %d breakpoints.\n", MAX_BREAKPOINTS);
    } else {
        debugger->breakpoints[debugger->breakpointCount++] = breakpoint;
        say(vm, "%d: %s:%d\n", debugger->breakpointCount, breakpoint.module, breakpoint.line);
    }
    return false;
}

// delete N: removes breakpoint N of the list; alone, all of them.
static bool commandDelete(NoxVM *vm, Debugger *debugger, const char *argument) {
    if (*argument == '\0') {
        debugger->breakpointCount = 0;
        listBreakpoints(vm, debugger);
        return false;
    }
    int number = atoi(argument);
    if (number < 1 || number > debugger->breakpointCount) {
        say(vm, "There is no breakpoint %s.\n", argument);
        return false;
    }
    memmove(&debugger->breakpoints[number - 1], &debugger->breakpoints[number],
            sizeof(Breakpoint) * (size_t)(debugger->breakpointCount - number));
    debugger->breakpointCount--;
    listBreakpoints(vm, debugger);
    return false;
}

static bool commandQuit(NoxVM *vm, Debugger *debugger, const char *argument) {
    (void)argument;
    nox_interrupt(vm);
    return goOn(debugger, GO_ON, 0);
}

static bool commandHelp(NoxVM *vm, Debugger *debugger, const char *argument);

static const struct {
    const char *name;
    const char *shortName;
    CommandFn run;
    const char *help;
} commands[] = {
    {"continue", "c", commandContinue, "go on to a breakpoint or debug.break()"},
    {"step", "s", commandStep, "go to the next line, into a function it calls"},
    {"next", "n", commandNext, "go to the next line of this function"},
    {"out", "o", commandOut, "go on until this function returns"},
    {"where", "w", commandWhere, "the functions running, innermost first"},
    {"frame", "f", commandFrame, "frame N: look at the function N calls up"},
    {"locals", "l", commandLocals, "the local variables there"},
    {"print", "p", commandPrint, "print NAME: a variable there, or a global"},
    {"break", "b", commandBreak, "break [MODULE:]LINE: stop there; alone: list them"},
    {"delete", "d", commandDelete, "delete [N]: remove breakpoint N, or all"},
    {"quit", "q", commandQuit, "stop the script with an error"},
    {"help", "h", commandHelp, "this"},
};

#define COMMAND_COUNT (sizeof(commands) / sizeof(commands[0]))

static bool commandHelp(NoxVM *vm, Debugger *debugger, const char *argument) {
    (void)debugger, (void)argument;
    for (size_t i = 0; i < COMMAND_COUNT; i++) {
        say(vm, "  %-9s %-2s %s\n", commands[i].name, commands[i].shortName, commands[i].help);
    }
    say(vm, "An empty line does the last command again.\n");
    return false;
}

// Runs one line of commands; true when the script is to go on.
static bool runCommand(NoxVM *vm, Debugger *debugger, char *line) {
    char *name = line + strspn(line, " \t");
    char *end = name + strcspn(name, " \t\r\n");
    char *argument = end + strspn(end, " \t");
    argument[strcspn(argument, "\r\n")] = '\0';
    for (char *last = argument + strlen(argument); last > argument && (last[-1] == ' ' || last[-1] == '\t');) {
        *--last = '\0';
    }
    *end = '\0';
    for (size_t i = 0; i < COMMAND_COUNT; i++) {
        if (strcmp(name, commands[i].name) == 0 || strcmp(name, commands[i].shortName) == 0) {
            return commands[i].run(vm, debugger, argument);
        }
    }
    say(vm, "No command '%s'; help lists them.\n", name);
    return false;
}

// Stops the script where it is and takes commands until one lets it go on.
static void stop(NoxVM *vm, Debugger *debugger, const char *why) {
    NoxFrame frame;
    if (!nox_get_frame(vm, 0, &frame)) {
        return;
    }
    char text[256];
    describeFrame(text, sizeof(text), &frame);
    say(vm, "%s %s", why, text);
    debugger->level = 0;

    char line[LINE_SIZE];
    char *last = debugger->last;
    for (;;) {
        if (!debugger->io.read(vm, line, sizeof(line), debugger->io.data)) {
            goOn(debugger, GO_ON, 0);  // No more commands: the script runs on.
            break;
        }
        if (line[strspn(line, " \t\r\n")] == '\0') {
            memcpy(line, last, LINE_SIZE);
        } else {
            memcpy(last, line, LINE_SIZE);
        }
        if (runCommand(vm, debugger, line)) {
            break;
        }
    }
    setHook(vm, debugger);
}

static bool atBreakpoint(Debugger *debugger, const char *module, int line) {
    for (int i = 0; i < debugger->breakpointCount; i++) {
        if (debugger->breakpoints[i].line == line && strcmp(debugger->breakpoints[i].module, module) == 0) {
            return true;
        }
    }
    return false;
}

// An error no try catches: the script stops where it was raised, with all
// its functions and variables still there, before it unwinds them.
static void stopAtError(NoxVM *vm, Debugger *debugger) {
    nox_get_error(vm);
    nox_get_field(vm, -1, "message");
    const char *message = nox_to_string(vm, -1, NULL);
    say(vm, "Error: %s\n", message != NULL ? message : "");
    nox_pop(vm, 2);
    stop(vm, debugger, "Error at");
    vm->lastError = NIL_VAL;  // Whoever stops next is not told of it.
}

static void debugHook(NoxVM *vm, int event, int line) {
    Debugger *debugger = vm->debugger;
    if (event == NOX_HOOK_ERROR) {
        stopAtError(vm, debugger);
        return;
    }
    switch (debugger->going) {
        case GO_STEP:
            stop(vm, debugger, "Stepped to");
            return;
        case GO_NEXT:
            if (depthOf(vm) <= debugger->depth) {
                stop(vm, debugger, "Stepped to");
                return;
            }
            break;
        case GO_OUT:
            if (depthOf(vm) < debugger->depth) {
                stop(vm, debugger, "Returned to");
                return;
            }
            break;
        case GO_ON:
            if (debugger->io.poll != NULL && ++debugger->lines >= POLL_LINES) {
                debugger->lines = 0;
                if (debugger->io.poll(vm, debugger->io.data)) {
                    stop(vm, debugger, "Paused at");
                    return;
                }
            }
            break;
    }
    NoxFrame frame;
    if (debugger->breakpointCount > 0 && nox_get_frame(vm, 0, &frame) && atBreakpoint(debugger, frame.module, line)) {
        stop(vm, debugger, "Breakpoint at");
    }
}

bool nox_debug_attach(NoxVM *vm, const NoxDebugIO *io) {
    if (io == NULL || io->read == NULL) {
        Debugger *debugger = vm->debugger;
        if (debugger != NULL) {
            nox_set_hook(vm, NULL, 0);
            nox_set_debug(vm, debugger->debugWas);
            noxFreeDebugger(vm);
        }
        return true;
    }
    if (vm->debugger != NULL || vm->profile != NULL) {
        return false;
    }
    Debugger *debugger = (Debugger *)noxRawReallocate(vm, NULL, sizeof(Debugger));
    memset(debugger, 0, sizeof(Debugger));
    debugger->io = *io;
    debugger->debugWas = vm->debugMarks;
    debugger->going = GO_STEP;  // Stops at the first line it sees.
    vm->debugger = debugger;
    nox_set_debug(vm, true);
    setHook(vm, debugger);
    return true;
}

void noxFreeDebugger(VM *vm) {
    noxRawReallocate(vm, vm->debugger, 0);
    vm->debugger = NULL;
}

/* The debug module. */

// break(): stops here when a debugger is attached; does nothing otherwise.
static int debugBreak(NoxVM *vm, int argc) {
    (void)argc;
    if (vm->debugger != NULL) {
        stop(vm, vm->debugger, "debug.break() in");
    }
    return 0;
}

// trace(): the functions running, innermost first, as a string.
static int debugTrace(NoxVM *vm, int argc) {
    (void)argc;
    char text[4096];
    size_t length = 0;
    NoxFrame frame;
    for (int level = 0; nox_get_frame(vm, level, &frame) && length < sizeof(text) - 1; level++) {
        int written = describeFrame(text + length, sizeof(text) - length, &frame);
        if (written < 0) {
            break;
        }
        length += (size_t)written;
    }
    if (length >= sizeof(text)) {
        length = sizeof(text) - 1;
    }
    nox_push_lstring(vm, text, length);
    return 1;
}

static const NoxFunction debugFunctions[] = {
    {"break", debugBreak, 0, 0},
    {"trace", debugTrace, 0, 0},
    {NULL, NULL, 0, 0},
};

void nox_open_debug(NoxVM *vm) {
    nox_new_library(vm, "debug", debugFunctions);
    nox_register_module(vm, "debug");
}
