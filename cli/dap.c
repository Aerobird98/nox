/* nox --dap: a debug adapter (the Debug Adapter Protocol) for editors.
 *
 * The editor launches a script through it, sets breakpoints in its files
 * and steps through it. The adapter runs the script in a VM of its own
 * under the library's debugger (nox_debug_attach) and drives the debugger
 * with the same commands a person types after `nox -d`: what the editor
 * asks to do becomes a line of commands, and what it asks to see (the
 * stack, the variables) is read with the debugging API while the script is
 * stopped. Messages are those of the language server (protocol.c).
 *
 * Two patterns of Game Programming Patterns hold it together:
 *
 * - Command: each request of the protocol is a row of `requests`, a name
 *   and the function that handles it.
 * - Event Queue: the debugger asks for its next command (readCommand);
 *   the requests that move the script, and the breakpoints the editor
 *   sends, post command lines to `queue`, which it is handed one at a
 *   time. While the queue is empty and the script is stopped, the adapter
 *   reads the editor's messages.
 *
 * Only one thread reads. While the script runs, the debugger asks every
 * thousand lines or so whether to pause (pollEditor): the messages that
 * have come are read then, and a pause, new breakpoints or the end stop
 * the script there.
 */

#include "dap.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "nox.h"
#include "protocol.h"

#define QUEUE_SIZE 128
#define CONSOLE_SIZE 16  // Console lines that wait for runConsole.
#define LINE_SIZE  600  // "break", a module name, a line and its options.
#define VALUES     100000  // variablesReference from here on: a list or map shown; below: a frame.
#define MAX_SHOWN  200     // Bytes of a value shown.
#define MAX_ITEMS  1000    // Items of a list or map shown.

typedef struct {
    char *path;
    int line;
    char options[280];  // The debugger's: after, every, if and log (see `break`).
} Breakpoint;

typedef struct {
    Channel channel;  // Reads and writes the messages.
    int seq;          // The number of the last message sent.

    // What the editor asked to launch.
    char *program;
    char **arguments;
    int argumentCount;
    bool stopOnEntry;
    bool configured;  // The editor has said configurationDone: the script runs once launched.
    char *test;       // The test of the program to debug ("test"), or NULL.
    char **libraries; // Folders of the application's modules written in Nox
    int libraryCount; // ("libraries"), looked in after the program's.
    char *console[CONSOLE_SIZE];  // Lines typed in the console while it ran,
    int consoleCount;             // for runConsole.

    Breakpoint *breakpoints;
    int breakpointCount;
    int breakpointCapacity;

    const DapRunner *runner;  // What runs the script.
    bool running;     // The script runs (or is stopped): it was launched and has not ended.
    NoxVM *script;    // The VM it runs in, as the debugger last asked from it.
    char name[256];   // The script's name in its VM.
    bool stopped;     // The debugger waits for commands.
    bool started;     // It has stopped once: the first stop is the entry.
    const char *reason;  // Why it stops next: "step", else "breakpoint".
    bool echo;        // What the debugger says goes to the editor's console.
    bool errors;      // It stops at errors no try catches (the editor's filter "uncaught").

    char queue[QUEUE_SIZE][LINE_SIZE];
    int head;
    int count;

    bool done;        // The editor said to disconnect.
    bool pausing;     // The editor asked to pause the running script.
    bool refresh;     // The breakpoints changed while it ran.
    // Step Back: asked (the script runs on to its frame's end without its
    // breakpoints), then taken (runConsole went back; the program stops
    // where it arrives, and its breakpoints are set again there).
    bool backAsked;
    bool backing;

    // The lists and maps shown while it is stopped, to look into.
    NoxHandle **values;
    int valueCount;
    int valueCapacity;
} Adapter;

/* Messages */

// Sends the message on top of the channel's stack, popped, numbered.
static void sendTop(Adapter *adapter) {
    NoxVM *vm = adapter->channel.vm;
    setNumber(vm, "seq", ++adapter->seq);
    char *body = encodeTop(&adapter->channel);
    sendText(body);
    free(body);
}

// Answers the request at [request] with the body on top of the stack
// (popped; nil for none), or as failed with [error].
static void respond(Adapter *adapter, int request, const char *error) {
    NoxVM *vm = adapter->channel.vm;
    nox_new_map(vm);
    setString(vm, "type", "response");
    nox_get_field(vm, request, "seq");
    nox_set_field(vm, -2, "request_seq");
    nox_get_field(vm, request, "command");
    nox_set_field(vm, -2, "command");
    nox_push_bool(vm, error == NULL);
    nox_set_field(vm, -2, "success");
    if (error != NULL) {
        setString(vm, "message", error);
    }
    nox_push_value(vm, -2);
    nox_set_field(vm, -2, "body");
    sendTop(adapter);
    nox_pop(vm, 1);  // The body.
}

// Sends the event [name] with the body on top of the stack, popped.
static void sendEvent(Adapter *adapter, const char *name) {
    NoxVM *vm = adapter->channel.vm;
    nox_new_map(vm);
    setString(vm, "type", "event");
    setString(vm, "event", name);
    nox_push_value(vm, -2);
    nox_set_field(vm, -2, "body");
    sendTop(adapter);
    nox_pop(vm, 1);  // The body.
}

static void sendOutput(Adapter *adapter, const char *category, const char *text) {
    NoxVM *vm = adapter->channel.vm;
    nox_new_map(vm);
    setString(vm, "category", category);
    setString(vm, "output", text);
    sendEvent(adapter, "output");
}

/* The queue of the debugger's commands */

static void post(Adapter *adapter, const char *command) {
    if (adapter->count == QUEUE_SIZE) {
        return;  // More than the editor could ask at once.
    }
    char *line = adapter->queue[(adapter->head + adapter->count++) % QUEUE_SIZE];
    snprintf(line, LINE_SIZE, "%s", command);
}

// The folders modules are found in: the program's (-1), then the
// application's libraries, as its loader looks.
static const char *folderAt(const Adapter *adapter, int i) {
    return i < 0 ? moduleFolder() : adapter->libraries[i];
}

// The module [path] is in [folder], named by `import` with dots, into
// [out]; false if it is not a .nox file there.
static bool moduleIn(const char *folder, const char *path, char *out, size_t size) {
    char start[NOX_PATH_MAX];
    size_t length = strlen(folder);
    // A folder named without its last slash gets one.
    const char *slash = length > 0 && strchr("/\\", folder[length - 1]) == NULL ? "/" : "";
    length += strlen(slash);
    size_t pathLength = strlen(path);
    if (length >= sizeof(start) || pathLength < length + 5 || strcmp(path + pathLength - 4, ".nox") != 0) {
        return false;
    }
    snprintf(start, sizeof(start), "%s%s", folder, slash);
    char head[NOX_PATH_MAX];
    snprintf(head, sizeof(head), "%.*s", (int)length, path);
    if (!samePath(head, start)) {
        return false;
    }
    snprintf(out, size, "%.*s", (int)(pathLength - length - 4), path + length);
    for (char *c = out; *c != '\0'; c++) {
        if (*c == '/' || *c == '\\') {
            *c = '.';
        }
    }
    return true;
}

// The module a file is to the script: the script itself, or a module of
// its folder or of a library's. False for another file.
static bool moduleOfPath(Adapter *adapter, const char *path, char *out, size_t size) {
    if (adapter->program != NULL && samePath(path, adapter->program)) {
        snprintf(out, size, "%s", adapter->name);
        return true;
    }
    for (int i = -1; i < adapter->libraryCount; i++) {
        if (moduleIn(folderAt(adapter, i), path, out, size)) {
            return true;
        }
    }
    return false;
}

// The file of [module], found as its loader finds it: the script, else the
// first folder that has it.
static bool fileOfModule(Adapter *adapter, const char *module, char *out, size_t size) {
    if (strcmp(module, adapter->name) == 0) {
        snprintf(out, size, "%s", adapter->program);
        return true;
    }
    for (int i = -1; i < adapter->libraryCount; i++) {
        if (modulePath(folderAt(adapter, i), module, out, size)) {
            FILE *file = fopen(out, "rb");
            if (file != NULL) {
                fclose(file);
                return true;
            }
        }
    }
    return false;
}

// Has the debugger's breakpoints made anew from the editor's.
static void postBreakpoints(Adapter *adapter) {
    post(adapter, "delete");
    for (int i = 0; i < adapter->breakpointCount; i++) {
        char module[256];
        if (moduleOfPath(adapter, adapter->breakpoints[i].path, module, sizeof(module))) {
            char command[LINE_SIZE];
            snprintf(command, sizeof(command), "break %.256s:%d%s", module, adapter->breakpoints[i].line,
                     adapter->breakpoints[i].options);
            post(adapter, command);
        }
    }
}

// The script goes on with [command]: continue, next, step or out.
static void resume(Adapter *adapter, const char *command, const char *reason) {
    post(adapter, command);
    adapter->reason = reason;
}

static void serve(Adapter *adapter);

// The lists and maps shown are let go once the script goes on.
static void forgetValues(Adapter *adapter) {
    for (int i = 0; i < adapter->valueCount; i++) {
        nox_unref(adapter->script, adapter->values[i]);
    }
    adapter->valueCount = 0;
}

// The debugger's read function: the next command of the queue. With none,
// the script is stopped: the editor is told, and its messages are read
// until one posts a command.
static bool readCommand(NoxVM *vm, char *line, size_t size, void *data) {
    Adapter *adapter = (Adapter *)data;
    adapter->echo = false;
    if (vm != adapter->script) {
        // The first stop of a VM, at its first line (an application may
        // load the scripts again in a new one): the breakpoints, then on,
        // unless the editor wants to stop at the entry of the first. The
        // main script's name is that of the module running there.
        adapter->script = vm;
        adapter->valueCount = 0;  // Those of a VM before are gone with it.
        NoxFrame frame;
        if (nox_get_frame(vm, 0, &frame) && frame.start == 0) {
            snprintf(adapter->name, sizeof(adapter->name), "%s", frame.module);
        }
        postBreakpoints(adapter);
        if (adapter->started || !adapter->stopOnEntry) {
            resume(adapter, "continue", "breakpoint");
        } else {
            adapter->reason = "entry";
        }
        adapter->started = true;
    }
    // Stopped at an error no try catches: the editor shows it there, or the
    // script goes on to fail when the editor does not want those stops.
    const char *error = NULL;
    int top = nox_get_top(vm);
    if (!adapter->stopped && adapter->count == 0 && nox_get_error(vm) == NOX_TYPE_ERROR) {
        nox_get_field(vm, -1, "message");
        error = nox_to_string(vm, -1, NULL);
        if (!adapter->errors) {
            post(adapter, "continue");
        }
    }
    if (adapter->backing && !adapter->stopped && adapter->count == 0) {
        // Arrived where Step Back went: the breakpoints again.
        adapter->backing = false;
        adapter->refresh = false;
        adapter->reason = "step";
        postBreakpoints(adapter);
    }
    while (adapter->count == 0) {
        if (!adapter->stopped) {
            adapter->stopped = true;
            NoxVM *channel = adapter->channel.vm;
            nox_new_map(channel);
            setString(channel, "reason", error != NULL ? "exception" : adapter->reason);
            if (error != NULL) {
                setString(channel, "text", error);
                setString(channel, "description", error);
            }
            setNumber(channel, "threadId", 1);
            sendEvent(adapter, "stopped");
        }
        serve(adapter);
        if (adapter->done && adapter->count == 0) {
            forgetValues(adapter);
            nox_set_top(vm, top);
            return false;
        }
    }
    const char *next = adapter->queue[adapter->head];
    adapter->head = (adapter->head + 1) % QUEUE_SIZE;
    adapter->count--;
    if (strcmp(next, "continue") == 0 || strcmp(next, "next") == 0 || strcmp(next, "step") == 0 ||
        strcmp(next, "out") == 0 || strcmp(next, "quit") == 0) {
        adapter->stopped = false;
        forgetValues(adapter);
    }
    snprintf(line, size, "%s", next);
    nox_set_top(vm, top);  // The error, if it was looked at.
    return true;
}

// The debugger asks it while the script runs on: the messages that have
// come are read, and the script stops for a pause (it waits then), for new
// breakpoints (it goes on with them) and for the end of the session.
static bool pollEditor(NoxVM *vm, void *data) {
    (void)vm;
    Adapter *adapter = (Adapter *)data;
    while (!adapter->done && inputWaiting(0)) {
        serve(adapter);
    }
    if (adapter->done) {
        post(adapter, "quit");
        return true;
    }
    if (adapter->refresh && !adapter->backAsked && !adapter->backing) {
        adapter->refresh = false;
        postBreakpoints(adapter);
        post(adapter, "continue");
        return true;
    }
    if (adapter->pausing) {
        adapter->pausing = false;
        adapter->reason = "pause";
        return true;
    }
    return false;
}

// What the debugger says: to the editor's console only for a command typed
// there.
static void writeSaid(NoxVM *vm, const char *text, void *data) {
    (void)vm;
    Adapter *adapter = (Adapter *)data;
    if (adapter->echo) {
        sendOutput(adapter, "console", text);
    }
}

/* Running the script */

static Adapter *running;  // The adapter whose script runs: its output goes there.

// What the script prints, to the editor's console.
static void printScript(const char *text, void *data) {
    sendOutput((Adapter *)data, "stdout", text);
}

static void writeScript(NoxVM *vm, const char *text) {
    (void)vm;
    printScript(text, running);
}

static void reportScript(NoxVM *vm, NoxErrorType type, const char *chunk, int line, const char *message) {
    (void)vm;
    char text[1024];
    nox_format_error(text, sizeof(text), type, chunk, line, message);
    sendOutput(running, "stderr", text);
}

// The nox command's runner: the script in a VM of its own, as nox runs it.
static int runOwnScript(const char *program, char **arguments, int count, const NoxDebugIO *io,
                        DapPrintFn print, void *printData, void *data) {
    (void)print, (void)data;
    char *source = tryReadFile(program);
    if (source == NULL) {
        char text[NOX_PATH_MAX + 64];
        snprintf(text, sizeof(text), "Could not open file '%s'.\n", program);
        sendOutput((Adapter *)printData, "stderr", text);
        return 74;  // EX_IOERR, as the command.
    }
    NoxConfig config;
    nox_init_config(&config);
    config.load = loadModule;
    config.write = writeScript;
    config.error = reportScript;
    NoxVM *vm = nox_new(&config);
    if (vm == NULL) {
        free(source);
        return 70;
    }
    running = (Adapter *)printData;
    openLibraries(vm);
    setArguments(vm, count, (const char **)arguments);
    setModuleDirectory(program);
    char name[256];
    scriptName(program, name, sizeof(name));
    nox_debug_attach(vm, io);
    int code = runSource(vm, name, source);
    free(source);
    nox_free(vm);
    return code;
}

static const DapRunner ownRunner = {runOwnScript, NULL, NULL, false, NULL};

// Runs the launched script to its end under the debugger.
static void runScript(Adapter *adapter) {
    NoxDebugIO io = {readCommand, writeSaid, adapter, pollEditor};
    adapter->running = true;
    running = adapter;
    int code;
    if (adapter->test != NULL) {
        // A test: the test runner runs the program and then the test, its
        // lines (ok or FAIL) in the console with what the scripts print.
        size_t size = strlen(adapter->program) + strlen(adapter->test) + 2;
        char *path = (char *)malloc(size);
        if (path == NULL) {
            code = 70;
        } else {
            snprintf(path, size, "%s:%s", adapter->program, adapter->test);
            TestOutput output = {printScript, writeScript, &io, adapter};
            const char *paths[] = {path};
            code = runTests(adapter->runner->tests, &output, paths, 1);
            free(path);
        }
    } else {
        code = adapter->runner->run(adapter->program, adapter->arguments, adapter->argumentCount, &io, printScript,
                                    adapter, adapter->runner->data);
    }
    adapter->running = false;
    adapter->script = NULL;  // Gone, with what it held.
    adapter->valueCount = 0;
    NoxVM *vm = adapter->channel.vm;
    nox_new_map(vm);
    setNumber(vm, "exitCode", code);
    sendEvent(adapter, "exited");
    nox_push_nil(vm);
    sendEvent(adapter, "terminated");
}

bool runConsole(NoxVM *vm) {
    Adapter *adapter = running;
    if (adapter == NULL || !adapter->running) {
        return true;
    }
    while (!adapter->done && inputWaiting(0)) {
        serve(adapter);
    }
    if (adapter->done) {
        return false;
    }
    if (adapter->backAsked) {
        adapter->backAsked = false;
        adapter->backing = adapter->runner->back(adapter->runner->data);
        if (!adapter->backing) {
            adapter->refresh = true;  // Its breakpoints again, as it runs on.
        }
    }
    // A mistake typed in the console is said, not stopped at.
    bool errors = adapter->errors;
    adapter->errors = false;
    for (int i = 0; i < adapter->consoleCount; i++) {
        const char *line = adapter->console[i];
        size_t length = strlen(line);
        while (length > 0 && (line[length - 1] == ' ' || line[length - 1] == '\t')) {
            length--;
        }
        bool statements = length > 0 && (line[length - 1] == ';' || line[length - 1] == '}');
        size_t size = length + 16;
        char *code = (char *)malloc(size);
        if (code != NULL) {
            snprintf(code, size, statements ? "%.*s\n" : "return %.*s\n;", (int)length, line);
            int top = nox_get_top(vm);
            NoxResult result = nox_load(vm, "console", code);
            if (result == NOX_OK) {
                result = nox_call(vm, 0);
            }
            if (result == NOX_OK && !statements) {
                const char *shown = nox_stringify(vm, -1, NULL);
                sendOutput(adapter, "console", shown != NULL ? shown : "");
                sendOutput(adapter, "console", "\n");
            }
            nox_set_top(vm, top);
            free(code);
        }
        free(adapter->console[i]);
    }
    adapter->consoleCount = 0;
    adapter->errors = errors;
    return true;
}

/* Requests (Command pattern: `requests` names the function of each) */

// [request] and [arguments] are stack indexes of the request and its
// arguments (nil when there are none). A handler answers it.
typedef void (*Handler)(Adapter *adapter, int request, int arguments);

static void initialize(Adapter *adapter, int request, int arguments) {
    (void)arguments;
    NoxVM *vm = adapter->channel.vm;
    nox_new_map(vm);
    nox_push_bool(vm, true);
    nox_set_field(vm, -2, "supportsConfigurationDoneRequest");
    nox_push_bool(vm, true);
    nox_set_field(vm, -2, "supportsEvaluateForHovers");
    nox_push_bool(vm, true);
    nox_set_field(vm, -2, "supportsConditionalBreakpoints");
    nox_push_bool(vm, true);
    nox_set_field(vm, -2, "supportsHitConditionalBreakpoints");
    nox_push_bool(vm, true);
    nox_set_field(vm, -2, "supportsLogPoints");
    nox_push_bool(vm, true);
    nox_set_field(vm, -2, "supportsSetVariable");
    nox_push_bool(vm, adapter->runner->back != NULL);
    nox_set_field(vm, -2, "supportsStepBack");
    nox_new_list(vm);
    nox_new_map(vm);
    setString(vm, "filter", "uncaught");
    setString(vm, "label", "Uncaught Errors");
    setString(vm, "description", "Stop where an error that no try catches is raised");
    nox_push_bool(vm, true);
    nox_set_field(vm, -2, "default");
    nox_append(vm, -2);
    nox_set_field(vm, -2, "exceptionBreakpointFilters");
    respond(adapter, request, NULL);
    nox_push_nil(vm);
    sendEvent(adapter, "initialized");
}

static void launch(Adapter *adapter, int request, int arguments) {
    NoxVM *vm = adapter->channel.vm;
    free(adapter->program);
    adapter->program = nox_is_map(vm, arguments) ? stringField(vm, arguments, "program") : NULL;
    if (adapter->program == NULL) {
        nox_push_nil(vm);
        respond(adapter, request, "Name the script to debug: \"program\" in launch.json.");
        return;
    }
    adapter->stopOnEntry = nox_get_field(vm, arguments, "stopOnEntry") == NOX_TYPE_BOOL && nox_to_bool(vm, -1);
    nox_pop(vm, 1);
    free(adapter->test);
    adapter->test = stringField(vm, arguments, "test");
    adapter->arguments = stringsField(vm, arguments, "args", &adapter->argumentCount);
    adapter->libraries = stringsField(vm, arguments, "libraries", &adapter->libraryCount);
    setModuleDirectory(adapter->program);
    scriptName(adapter->program, adapter->name, sizeof(adapter->name));
    nox_push_nil(vm);
    respond(adapter, request, NULL);
    // The editor may finish its configuration before it launches (the
    // initialized event comes before launch).
    if (adapter->configured && !adapter->running) {
        runScript(adapter);
    }
}

// The editor's exception filters: "uncaught" stops at errors no try
// catches.
static void setExceptionBreakpoints(Adapter *adapter, int request, int arguments) {
    NoxVM *vm = adapter->channel.vm;
    adapter->errors = false;
    if (nox_get_field(vm, arguments, "filters") == NOX_TYPE_LIST) {
        for (int i = 0; i < nox_len(vm, -1); i++) {
            nox_push_number(vm, i);
            nox_get_index(vm, -2);
            const char *filter = nox_to_string(vm, -1, NULL);
            adapter->errors = adapter->errors || (filter != NULL && strcmp(filter, "uncaught") == 0);
            nox_pop(vm, 1);
        }
    }
    nox_pop(vm, 1);
    nox_push_nil(vm);
    respond(adapter, request, NULL);
}

// A SourceBreakpoint's condition, hit condition and log message (on top)
// as the options of the debugger's `break`. A hit condition "N" (or ">= N")
// stops from the Nth time on, "% N" at every Nth.
static void readBreakpointOptions(NoxVM *vm, Breakpoint *breakpoint) {
    char *condition = stringField(vm, -1, "condition");
    char *hits = stringField(vm, -1, "hitCondition");
    char *log = stringField(vm, -1, "logMessage");
    size_t size = sizeof(breakpoint->options);
    int length = 0;
    breakpoint->options[0] = '\0';
    const char *count = hits != NULL ? hits + strcspn(hits, "0123456789") : "";
    if (*count != '\0') {
        bool every = strchr(hits, '%') != NULL;
        length += snprintf(breakpoint->options, size, " %s %d", every ? "every" : "after", atoi(count));
    }
    if (condition != NULL && condition[strspn(condition, " \t")] != '\0' && length < (int)size) {
        length += snprintf(breakpoint->options + length, size - (size_t)length, " if %s", condition);
    }
    if (log != NULL && log[0] != '\0' && length < (int)size) {
        snprintf(breakpoint->options + length, size - (size_t)length, " log %s", log);
    }
    free(condition);
    free(hits);
    free(log);
}

static void setBreakpoints(Adapter *adapter, int request, int arguments) {
    NoxVM *vm = adapter->channel.vm;
    char *path = NULL;
    if (nox_get_field(vm, arguments, "source") == NOX_TYPE_MAP) {
        path = stringField(vm, -1, "path");
    }
    nox_pop(vm, 1);
    if (path == NULL) {
        nox_push_nil(vm);
        respond(adapter, request, "No source path");
        return;
    }
    // The file's breakpoints are replaced by these.
    int kept = 0;
    for (int i = 0; i < adapter->breakpointCount; i++) {
        if (samePath(adapter->breakpoints[i].path, path)) {
            free(adapter->breakpoints[i].path);
        } else {
            adapter->breakpoints[kept++] = adapter->breakpoints[i];
        }
    }
    adapter->breakpointCount = kept;

    nox_new_map(vm);  // The body.
    nox_new_list(vm);
    if (nox_get_field(vm, arguments, "breakpoints") == NOX_TYPE_LIST) {
        int count = (int)nox_len(vm, -1);
        for (int i = 0; i < count; i++) {
            nox_push_number(vm, i);
            nox_get_index(vm, -2);
            int line = numberField(vm, -1, "line");
            if (line <= 0) {
                nox_pop(vm, 1);
                continue;
            }
            adapter->breakpoints = (Breakpoint *)grow(adapter->breakpoints, &adapter->breakpointCapacity,
                                                      adapter->breakpointCount, sizeof(Breakpoint));
            Breakpoint *breakpoint = &adapter->breakpoints[adapter->breakpointCount++];
            breakpoint->path = copyText(path, strlen(path));
            breakpoint->line = line;
            readBreakpointOptions(vm, breakpoint);
            nox_pop(vm, 1);
            nox_new_map(vm);
            nox_push_bool(vm, true);
            nox_set_field(vm, -2, "verified");
            setNumber(vm, "line", line);
            nox_append(vm, -3);
        }
    }
    nox_pop(vm, 1);
    nox_set_field(vm, -2, "breakpoints");
    free(path);
    if (adapter->stopped) {
        postBreakpoints(adapter);  // At once,
    } else if (adapter->running) {
        adapter->refresh = true;  // when the running script is next asked (pollEditor),
    }                             // or at the first stop.
    respond(adapter, request, NULL);
}

static void configurationDone(Adapter *adapter, int request, int arguments) {
    (void)arguments;
    nox_push_nil(adapter->channel.vm);
    respond(adapter, request, NULL);
    adapter->configured = true;
    if (adapter->program != NULL && !adapter->running) {
        runScript(adapter);
    }
}

static void threads(Adapter *adapter, int request, int arguments) {
    (void)arguments;
    NoxVM *vm = adapter->channel.vm;
    nox_new_map(vm);
    nox_new_list(vm);
    nox_new_map(vm);
    setNumber(vm, "id", 1);
    setString(vm, "name", "main");
    nox_append(vm, -2);
    nox_set_field(vm, -2, "threads");
    respond(adapter, request, NULL);
}

// Pushes the source of the module [module]: its file.
static void pushSource(Adapter *adapter, const char *module) {
    NoxVM *vm = adapter->channel.vm;
    nox_new_map(vm);
    setString(vm, "name", module);
    char path[NOX_PATH_MAX];
    if (fileOfModule(adapter, module, path, sizeof(path))) {
        setString(vm, "path", path);
    }
}

static void stackTrace(Adapter *adapter, int request, int arguments) {
    (void)arguments;
    NoxVM *vm = adapter->channel.vm;
    nox_new_map(vm);
    nox_new_list(vm);
    NoxFrame frame;
    int level = 0;
    for (; adapter->script != NULL && nox_get_frame(adapter->script, level, &frame); level++) {
        char name[300];
        if (frame.start == 0) {
            snprintf(name, sizeof(name), "top level of %s", frame.module);
        } else {
            snprintf(name, sizeof(name), "%s", frame.function);
        }
        nox_new_map(vm);
        setNumber(vm, "id", level);
        setString(vm, "name", name);
        pushSource(adapter, frame.module);
        nox_set_field(vm, -2, "source");
        setNumber(vm, "line", frame.line);
        setNumber(vm, "column", 1);
        nox_append(vm, -2);
    }
    nox_set_field(vm, -2, "stackFrames");
    setNumber(vm, "totalFrames", level);
    respond(adapter, request, NULL);
}

static void scopes(Adapter *adapter, int request, int arguments) {
    NoxVM *vm = adapter->channel.vm;
    int level = numberField(vm, arguments, "frameId");
    nox_new_map(vm);
    nox_new_list(vm);
    nox_new_map(vm);
    setString(vm, "name", "Locals");
    setNumber(vm, "variablesReference", level + 1);  // 0 means none.
    nox_push_bool(vm, false);
    nox_set_field(vm, -2, "expensive");
    nox_append(vm, -2);
    nox_set_field(vm, -2, "scopes");
    respond(adapter, request, NULL);
}

// Pushes a value of the script's, on top of its stack, as text (left there),
// cut short when long: a list or map is looked into instead.
static void pushShown(Adapter *adapter) {
    size_t length = 0;
    const char *text = nox_stringify(adapter->script, -1, &length);
    if (length > MAX_SHOWN) {
        char shown[MAX_SHOWN + 4];
        memcpy(shown, text, MAX_SHOWN);
        memcpy(shown + MAX_SHOWN, "...", 4);
        nox_push_string(adapter->channel.vm, shown);
    } else {
        nox_push_lstring(adapter->channel.vm, text, length);
    }
    nox_pop(adapter->script, 1);
}

// The variablesReference of the value on top of the script's stack (left
// there): a list or map with something in it can be looked into.
static int referenceOf(Adapter *adapter) {
    NoxVM *script = adapter->script;
    if ((!nox_is_list(script, -1) && !nox_is_map(script, -1)) || nox_len(script, -1) <= 0) {
        return 0;
    }
    if (adapter->valueCount == adapter->valueCapacity) {
        adapter->values = (NoxHandle **)grow(adapter->values, &adapter->valueCapacity, adapter->valueCount,
                                             sizeof(NoxHandle *));
    }
    adapter->values[adapter->valueCount] = nox_ref(script, -1);
    return VALUES + adapter->valueCount++;
}

// Adds to the list on top of the channel's stack a variable named [name]
// whose value is on top of the script's stack (popped).
static void addVariable(Adapter *adapter, const char *name) {
    NoxVM *vm = adapter->channel.vm;
    nox_new_map(vm);
    setString(vm, "name", name);
    setNumber(vm, "variablesReference", referenceOf(adapter));
    pushShown(adapter);
    nox_set_field(vm, -2, "value");
    nox_append(vm, -2);
    nox_pop(adapter->script, 1);
}

// The items of a list or map shown: [index], or the key.
static void addItems(Adapter *adapter, int value) {
    NoxVM *script = adapter->script;
    int base = nox_get_top(script);
    nox_push_ref(script, adapter->values[value]);
    bool list = nox_is_list(script, -1);
    nox_push_nil(script);
    for (int count = 0; count < MAX_ITEMS && nox_next(script, -2); count++) {
        char name[MAX_SHOWN + 4];
        if (list) {
            snprintf(name, sizeof(name), "[%d]", (int)nox_to_number(script, -2));
        } else if (nox_is_string(script, -2)) {
            snprintf(name, sizeof(name), "%s", nox_to_string(script, -2, NULL));
        } else {
            nox_push_value(script, -2);
            snprintf(name, sizeof(name), "[%s]", nox_stringify(script, -1, NULL));
            nox_pop(script, 2);
        }
        addVariable(adapter, name);  // Pops the item; its key stays for the next.
    }
    nox_set_top(script, base);
}

static void variables(Adapter *adapter, int request, int arguments) {
    NoxVM *vm = adapter->channel.vm;
    int reference = numberField(vm, arguments, "variablesReference");
    nox_new_map(vm);
    nox_new_list(vm);
    if (adapter->script != NULL && reference >= VALUES && reference - VALUES < adapter->valueCount) {
        addItems(adapter, reference - VALUES);
    }
    for (int i = 0; adapter->script != NULL && reference > 0 && reference < VALUES; i++) {
        const char *local = nox_get_local(adapter->script, reference - 1, i);
        if (local == NULL) {
            break;
        }
        char name[256];
        snprintf(name, sizeof(name), "%s", local);  // Its text may go with the value.
        addVariable(adapter, name);
    }
    nox_set_field(vm, -2, "variables");
    respond(adapter, request, NULL);
}

// Pops the value on top of the script's stack into variable [name] of what
// [reference] shows: a function's locals, or a list's or map's items.
static bool storeVariable(Adapter *adapter, int reference, const char *name) {
    NoxVM *script = adapter->script;
    if (reference > 0 && reference < VALUES) {
        for (int i = 0;; i++) {
            const char *local = nox_get_local(script, reference - 1, i);
            if (local == NULL) {
                break;
            }
            bool found = strcmp(local, name) == 0;
            nox_pop(script, 1);
            if (found) {
                return nox_set_local(script, reference - 1, i);
            }
        }
    } else if (reference >= VALUES && reference - VALUES < adapter->valueCount) {
        int base = nox_get_top(script) - 1;
        nox_push_ref(script, adapter->values[reference - VALUES]);
        if (nox_is_list(script, -1) && name[0] == '[') {
            nox_push_number(script, atoi(name + 1));
        } else if (nox_is_map(script, -1) && name[0] != '[') {
            nox_push_string(script, name);
        } else {
            nox_set_top(script, base);
            return false;
        }
        nox_push_value(script, base + 1);  // The value.
        bool stored = nox_set_index(script, base + 2);
        nox_set_top(script, base);
        return stored;
    }
    nox_pop(script, 1);
    return false;
}

// setVariable: a variable shown gets the value of a watch expression
// typed for it (`12`, `"goblin"`, `hp * 2`).
static void setVariable(Adapter *adapter, int request, int arguments) {
    NoxVM *vm = adapter->channel.vm;
    int reference = numberField(vm, arguments, "variablesReference");
    char *name = stringField(vm, arguments, "name");
    char *value = stringField(vm, arguments, "value");
    int level = reference > 0 && reference < VALUES ? reference - 1 : 0;
    if (name == NULL || value == NULL || adapter->script == NULL || !adapter->stopped) {
        nox_push_nil(vm);
        respond(adapter, request, "Not stopped");
    } else if (!nox_debug_watch(adapter->script, level, value)) {
        char why[128];
        snprintf(why, sizeof(why), "%s", nox_to_string(adapter->script, -1, NULL));
        nox_pop(adapter->script, 1);
        nox_push_nil(vm);
        respond(adapter, request, why);
    } else {
        nox_push_value(adapter->script, -1);  // One to keep, one to show.
        if (!storeVariable(adapter, reference, name)) {
            nox_pop(adapter->script, 1);
            nox_push_nil(vm);
            respond(adapter, request, "That cannot be set");
        } else {
            nox_new_map(vm);
            setNumber(vm, "variablesReference", referenceOf(adapter));
            pushShown(adapter);
            nox_set_field(vm, -2, "value");
            respond(adapter, request, NULL);
        }
    }
    free(name);
    free(value);
}

// A watch or the pointer resting on a name shows a watch expression
// (nox_debug_watch: hero.hp, items[2], #list). In the debug console, the
// same while stopped, its value the answer; a line that is no expression
// is a command of the debugger (help lists them), its answer shown there.
static void evaluate(Adapter *adapter, int request, int arguments) {
    NoxVM *vm = adapter->channel.vm;
    char *expression = stringField(vm, arguments, "expression");
    char *context = stringField(vm, arguments, "context");
    int level = numberField(vm, arguments, "frameId");
    if (level < 0) {
        level = 0;
    }
    bool repl = context != NULL && strcmp(context, "repl") == 0;
    if (expression != NULL && repl && adapter->running && !adapter->stopped && adapter->runner->console &&
        adapter->consoleCount < CONSOLE_SIZE) {
        // Run between two frames by runConsole.
        adapter->console[adapter->consoleCount++] = expression;
        expression = NULL;
        nox_new_map(vm);
        setString(vm, "result", "");
        setNumber(vm, "variablesReference", 0);
        respond(adapter, request, NULL);
    } else if (expression == NULL || adapter->script == NULL || !adapter->stopped) {
        nox_push_nil(vm);
        respond(adapter, request, "Not stopped");
    } else if (nox_debug_watch(adapter->script, level, expression)) {
        nox_new_map(vm);
        setNumber(vm, "variablesReference", referenceOf(adapter));
        pushShown(adapter);
        nox_set_field(vm, -2, "result");
        respond(adapter, request, NULL);
    } else if (repl) {
        // Typed in the console and no expression there: a command of the
        // debugger (where, break 12, help).
        nox_pop(adapter->script, 1);  // Why it is no expression.
        post(adapter, expression);
        adapter->echo = true;
        nox_new_map(vm);
        setString(vm, "result", "");
        setNumber(vm, "variablesReference", 0);
        respond(adapter, request, NULL);
    } else {
        char why[128];
        snprintf(why, sizeof(why), "%s", nox_to_string(adapter->script, -1, NULL));
        nox_pop(adapter->script, 1);
        nox_push_nil(vm);
        respond(adapter, request, why);
    }
    free(expression);
    free(context);
}

static void moveOn(Adapter *adapter, int request, const char *command, const char *reason) {
    NoxVM *vm = adapter->channel.vm;
    if (adapter->stopped) {
        resume(adapter, command, reason);
    }
    nox_new_map(vm);
    nox_push_bool(vm, true);
    nox_set_field(vm, -2, "allThreadsContinued");
    respond(adapter, request, NULL);
}

static void continueRequest(Adapter *adapter, int request, int arguments) {
    (void)arguments;
    moveOn(adapter, request, "continue", "breakpoint");
}

static void nextRequest(Adapter *adapter, int request, int arguments) {
    (void)arguments;
    moveOn(adapter, request, "next", "step");
}

static void stepIn(Adapter *adapter, int request, int arguments) {
    (void)arguments;
    moveOn(adapter, request, "step", "step");
}

static void stepOut(Adapter *adapter, int request, int arguments) {
    (void)arguments;
    moveOn(adapter, request, "out", "step");
}

// Step Back: the script runs on without its breakpoints to the end of its
// frame, where runConsole goes back (DapRunner.back).
static void stepBack(Adapter *adapter, int request, int arguments) {
    (void)arguments;
    if (adapter->stopped && adapter->runner->back != NULL && adapter->runner->console && adapter->test == NULL) {
        adapter->backAsked = true;
        post(adapter, "delete");
        resume(adapter, "continue", "step");
    }
    nox_push_nil(adapter->channel.vm);
    respond(adapter, request, NULL);
}

// Ends the session; a script that is stopped is stopped for good.
// Stops the running script where it is, the next time it is asked
// (pollEditor).
static void pause(Adapter *adapter, int request, int arguments) {
    (void)arguments;
    if (adapter->running && !adapter->stopped) {
        adapter->pausing = true;
    }
    nox_push_nil(adapter->channel.vm);
    respond(adapter, request, NULL);
}

static void disconnect(Adapter *adapter, int request, int arguments) {
    (void)arguments;
    if (adapter->stopped) {
        post(adapter, "quit");
    }
    adapter->done = true;
    nox_push_nil(adapter->channel.vm);
    respond(adapter, request, NULL);
}

static const struct {
    const char *command;
    Handler handle;
} requests[] = {
    {"initialize", initialize},
    {"launch", launch},
    {"setBreakpoints", setBreakpoints},
    {"setExceptionBreakpoints", setExceptionBreakpoints},
    {"configurationDone", configurationDone},
    {"threads", threads},
    {"stackTrace", stackTrace},
    {"scopes", scopes},
    {"variables", variables},
    {"evaluate", evaluate},
    {"setVariable", setVariable},
    {"continue", continueRequest},
    {"next", nextRequest},
    {"stepIn", stepIn},
    {"stepOut", stepOut},
    {"stepBack", stepBack},
    {"pause", pause},
    {"disconnect", disconnect},
    {"terminate", disconnect},
    {NULL, NULL},
};

/* The loop */

// Handles one message: decoded, then given to the handler of its command.
static void handle(Adapter *adapter, const char *body) {
    NoxVM *vm = adapter->channel.vm;
    int base = nox_get_top(vm);
    if (!decodeMessage(&adapter->channel, body)) {
        return;
    }
    int request = base + 1;
    char *command = stringField(vm, request, "command");
    nox_get_field(vm, request, "arguments");
    int arguments = base + 2;
    int i = 0;
    while (command != NULL && requests[i].command != NULL && strcmp(requests[i].command, command) != 0) {
        i++;
    }
    if (command != NULL && requests[i].command != NULL) {
        requests[i].handle(adapter, request, arguments);
    } else if (command != NULL) {
        nox_push_nil(vm);
        respond(adapter, request, "Not supported");
    }
    free(command);
    nox_set_top(vm, base);
}

// Reads and handles one message; at the end of the input, the session is
// over.
static void serve(Adapter *adapter) {
    char *body = readMessage();
    if (body == NULL) {
        adapter->done = true;
        return;
    }
    handle(adapter, body);
    free(body);
}

int runDebugAdapter(const DapRunner *runner) {
    Adapter adapter;
    memset(&adapter, 0, sizeof(adapter));
    adapter.runner = runner != NULL ? runner : &ownRunner;
    adapter.reason = "breakpoint";
    adapter.errors = true;  // The filter's default.
    // Unbuffered, so that what waits to be read waits in the pipe, where
    // inputWaiting sees it, and not in a buffer of the C library.
    setvbuf(stdin, NULL, _IONBF, 0);
    NoxVM *vm = nox_new(NULL);
    if (vm == NULL) {
        return 70;
    }
    openLibraries(vm);
    openChannel(&adapter.channel, vm);
    while (!adapter.done) {
        serve(&adapter);
    }
    closeChannel(&adapter.channel);
    nox_free(vm);
    free(adapter.program);
    free(adapter.test);
    for (int i = 0; i < adapter.consoleCount; i++) {
        free(adapter.console[i]);
    }
    freeStrings(adapter.arguments, adapter.argumentCount);
    freeStrings(adapter.libraries, adapter.libraryCount);
    for (int i = 0; i < adapter.breakpointCount; i++) {
        free(adapter.breakpoints[i].path);
    }
    free(adapter.breakpoints);
    free(adapter.values);
    return 0;
}
