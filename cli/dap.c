/* nox --dap: a debug adapter (the Debug Adapter Protocol) for editors.
 *
 * The editor launches a script through it, sets breakpoints in its files
 * and steps through it. The adapter runs the script in a VM of its own
 * under the library's debugger (nox_debug_attach) and drives it with the
 * commands a person types after `nox -d`. What the editor asks to see is
 * read with the debugging API while the script is stopped. Messages are
 * those of the language server (protocol.c).
 */

#include "dap.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "nox.h"
#include "protocol.h"

#define VALUES    100000  // variablesReference from here on: a list or map shown; below: a frame.
#define MAX_ITEMS 1000    // Items of a list or map shown.

typedef struct {
    char *path;
    int line;
    char *options;  // The debugger's: after, every, if and log (see `break`).
} Breakpoint;

typedef struct {
    Channel channel;  // Reads and writes the messages.
    int seq;          // The number of the last message sent.

    // What the editor asked to launch.
    char *program;
    char **arguments;
    int argumentCount;
    bool stopOnEntry;
    char *test;        // The test of the program to debug ("test"), or NULL.
    char **libraries;  // Folders of the application's modules written in Nox
    int libraryCount;  // ("libraries"), looked in after the program's.
    // It runs once it was launched and the editor has done its
    // configuration, in whatever order.
    bool launched;
    bool configured;

    LIST(char *) console;  // Lines typed in the console while it ran, for runConsole.
    LIST(Breakpoint) breakpoints;

    const DapRunner *runner;  // What runs the script.
    bool running;             // The script runs (or is stopped): it has not ended.
    NoxVM *script;            // The VM it runs in, as the debugger last asked from it.
    char name[256];           // The script's name in its VM.
    bool stopped;             // The debugger waits for commands.
    bool started;             // It has stopped once: the first stop is the entry.
    const char *reason;       // Why it stops next, as the editor is told.
    bool echo;                // What the debugger says goes to the editor's console.
    bool errors;              // It stops at errors no try catches (the editor's filter "uncaught").

    LIST(char *) commands;  // For the debugger, in order,
    int taken;              // so many of them handed to it.

    bool muted;    // What is typed there is still to be read another way: no output.
    bool done;     // The editor said to disconnect.
    bool pausing;  // The editor asked to pause the running script.
    bool refresh;  // The breakpoints changed while it ran.
    // Step Back: asked (the script runs on to its frame's end without its
    // breakpoints), then taken (runConsole went back; the program stops
    // where it arrives, and its breakpoints are set again there).
    bool backAsked;
    bool backing;

    // The lists and maps shown while it is stopped, to look into.
    LIST(NoxHandle *) values;
} Adapter;

/* Messages */

// The message being handled is at the bottom of the channel's stack: the
// request, and its arguments (nil when there are none).
enum { REQUEST = 1, ARGUMENTS };

// Sends the message on top of the channel's stack, popped, numbered.
static void sendTop(Adapter *adapter) {
    setNumber(adapter->channel.vm, "seq", ++adapter->seq);
    char *body = encodeTop(&adapter->channel);
    sendText(body);
    free(body);
}

// Answers the request being handled with the body its handler left on the
// stack (nothing for none), or says [why] it is refused.
static void respond(Adapter *adapter, const char *why) {
    NoxVM *vm = adapter->channel.vm;
    bool body = nox_get_top(vm) > ARGUMENTS;
    nox_new_map(vm);
    setString(vm, "type", "response");
    nox_get_field(vm, REQUEST, "seq");
    nox_set_field(vm, -2, "request_seq");
    nox_get_field(vm, REQUEST, "command");
    nox_set_field(vm, -2, "command");
    setBool(vm, "success", why == NULL);
    if (why != NULL) {
        setString(vm, "message", why);
    } else if (body) {
        nox_push_value(vm, -2);
        nox_set_field(vm, -2, "body");
    }
    sendTop(adapter);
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
    if (adapter->muted) {
        return;
    }
    NoxVM *vm = adapter->channel.vm;
    nox_new_map(vm);
    setString(vm, "category", category);
    setString(vm, "output", text);
    sendEvent(adapter, "output");
}

/* The files of modules */

// The folders modules are found in: the program's (-1), then the
// application's libraries, as its loader looks.
static const char *folderAt(const Adapter *adapter, int i) {
    return i < 0 ? moduleFolder() : adapter->libraries[i];
}

// The name by which `import` finds the file [path] in [folder], with dots
// for the folders in it, into [out]; false if it finds it by none.
static bool moduleIn(const char *folder, const char *path, char *out, size_t size) {
    char file[NOX_PATH_MAX];
    if (!modulePath(folder, "", file, sizeof(file))) {
        return false;
    }
    int extension = (int)strlen(".nox");
    int start = (int)strlen(file) - extension;
    int length = (int)strlen(path) - extension - start;
    if (length <= 0) {
        return false;
    }
    snprintf(out, size, "%.*s", length, path + start);
    for (char *c = out; *c != '\0'; c++) {
        if (*c == '/' || *c == '\\') {
            *c = '.';
        }
    }
    return modulePath(folder, out, file, sizeof(file)) && samePath(file, path);
}

// The module a file is to the script: the script itself, or a module of
// its folder or of a library's. False for another file.
static bool moduleOfPath(const Adapter *adapter, const char *path, char *out, size_t size) {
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
static bool fileOfModule(const Adapter *adapter, const char *module, char *out, size_t size) {
    if (strcmp(module, adapter->name) == 0) {
        snprintf(out, size, "%s", adapter->program);
        return true;
    }
    for (int i = -1; i < adapter->libraryCount; i++) {
        if (modulePath(folderAt(adapter, i), module, out, size) && fileExists(out)) {
            return true;
        }
    }
    return false;
}

/* The queue of the debugger's commands
 *
 * The Event Queue pattern: the debugger asks for its next command
 * (readCommand). The requests that move the script, and the breakpoints
 * the editor sends, post command lines, which the debugger is handed one
 * at a time. While none waits and the script is stopped, the adapter reads
 * the editor's messages.
 */

static void post(Adapter *adapter, const char *command) {
    *ADD(char *, adapter->commands) = copyText(command, strlen(command));
}

// Hands the debugger the first command that waits.
static void takeCommand(Adapter *adapter, char *line, size_t size) {
    char *command = adapter->commands.values[adapter->taken++];
    snprintf(line, size, "%s", command);
    free(command);
    if (adapter->taken == adapter->commands.count) {
        adapter->taken = adapter->commands.count = 0;
    }
}

// Whether the debugger's command [line], posted here or typed by a person,
// lets the script go on: by its name or that name's first letter.
static bool goesOn(const char *line) {
    static const char *const names[] = {"continue", "next", "step", "out", "quit"};
    line += strspn(line, " \t");
    size_t length = strcspn(line, " \t\r\n");
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        if ((length == 1 || length == strlen(names[i])) && strncmp(line, names[i], length) == 0) {
            return true;
        }
    }
    return false;
}

// Has the debugger's breakpoints made anew from the editor's.
static void postBreakpoints(Adapter *adapter) {
    post(adapter, "delete");
    for (int i = 0; i < adapter->breakpoints.count; i++) {
        const Breakpoint *breakpoint = &adapter->breakpoints.values[i];
        char module[256];
        if (moduleOfPath(adapter, breakpoint->path, module, sizeof(module))) {
            char *command = formatText("break %s:%d%s", module, breakpoint->line, breakpoint->options);
            post(adapter, command);
            free(command);
        }
    }
}

static void serve(Adapter *adapter);

// The lists and maps shown are let go once the script goes on.
static void forgetValues(Adapter *adapter) {
    for (int i = 0; i < adapter->values.count; i++) {
        nox_unref(adapter->script, adapter->values.values[i]);
    }
    adapter->values.count = 0;
}

// The first stop of a VM, at its first line (an application may load the
// scripts again in a new one): the breakpoints, then on, unless the editor
// wants to stop at the entry of the first.
static void enter(Adapter *adapter, NoxVM *vm) {
    adapter->script = vm;
    adapter->values.count = 0;  // Those of a VM before are gone with it.
    // The main script's name is that of the module running there.
    NoxFrame frame;
    if (nox_get_frame(vm, 0, &frame) && frame.start == 0) {
        snprintf(adapter->name, sizeof(adapter->name), "%s", frame.module);
    }
    postBreakpoints(adapter);
    if (adapter->started || !adapter->stopOnEntry) {
        post(adapter, "continue");
    } else {
        adapter->reason = "entry";
    }
    adapter->started = true;
}

// Tells the editor that the script is stopped: at an [error] no try
// catches, or for another reason (NULL).
static void tellStopped(Adapter *adapter, const char *error) {
    NoxVM *vm = adapter->channel.vm;
    nox_new_map(vm);
    setString(vm, "reason", error != NULL ? "exception" : adapter->reason);
    if (error != NULL) {
        setString(vm, "text", error);
        setString(vm, "description", error);
    }
    setNumber(vm, "threadId", 1);
    sendEvent(adapter, "stopped");
}

// The debugger's read function: the next command that waits. With none,
// the script is stopped: the editor is told, and its messages are read
// until one posts a command.
static bool readCommand(NoxVM *vm, char *line, size_t size, void *data) {
    Adapter *adapter = (Adapter *)data;
    adapter->echo = false;
    if (vm != adapter->script) {
        enter(adapter, vm);
    }
    int top = nox_get_top(vm);
    if (!adapter->stopped && adapter->commands.count == 0 && !adapter->done) {
        // At an error no try catches the editor shows it there, or the
        // script goes on to fail when the editor does not want those stops.
        const char *error = NULL;
        if (nox_get_error(vm) == NOX_TYPE_ERROR) {
            nox_get_field(vm, -1, "message");
            error = nox_to_string(vm, -1, NULL);
        }
        if (error != NULL && !adapter->errors) {
            post(adapter, "continue");
        } else if (adapter->backing) {
            // Arrived where Step Back went: the breakpoints again.
            adapter->backing = false;
            adapter->refresh = false;
            adapter->reason = "step";
            postBreakpoints(adapter);
        } else {
            adapter->stopped = true;
            tellStopped(adapter, error);
        }
    }
    while (adapter->commands.count == 0 && !adapter->done) {
        serve(adapter);
    }
    nox_set_top(vm, top);  // The error, if it was looked at.
    bool waits = adapter->commands.count > 0;
    if (waits) {
        takeCommand(adapter, line, size);
    }
    if (!waits || goesOn(line)) {
        adapter->stopped = false;
        adapter->reason = waits && strchr("nso", line[strspn(line, " \t")]) != NULL ? "step" : "breakpoint";
        forgetValues(adapter);
    }
    return waits;
}

// The debugger asks it every thousand lines or so while the script runs
// on. Only one thread reads, so the messages that have come are read here,
// and the script stops for a pause (it waits then), for new breakpoints
// (it goes on with them) and for the end of the session.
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
        char *text = formatText("Could not open file '%s'.\n", program);
        sendOutput((Adapter *)printData, "stderr", text);
        free(text);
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
    openLibraries(vm);
    setArguments(vm, count, (const char **)arguments);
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
    const DapRunner *runner = adapter->runner;
    adapter->running = true;
    running = adapter;
    int code;
    if (adapter->test != NULL) {
        // A test: the test runner runs the program and then the test, its
        // lines (ok or FAIL) in the console with what the scripts print.
        char *path = formatText("%s:%s", adapter->program, adapter->test);
        TestOutput output = {printScript, writeScript, &io, adapter};
        const char *paths[] = {path};
        code = runTests(runner->tests, &output, paths, 1);
        free(path);
    } else {
        code = runner->run(adapter->program, adapter->arguments, adapter->argumentCount, &io, printScript, adapter, runner->data);
    }
    adapter->running = adapter->stopped = false;
    adapter->script = NULL;  // Gone, with what it held.
    adapter->values.count = 0;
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
    for (int i = 0; i < adapter->console.count; i++) {
        int top = nox_get_top(vm);
        bool echo;
        if (loadTyped(vm, "console", adapter->console.values[i], &echo, &adapter->muted) && nox_call(vm, 0) == NOX_OK && echo) {
            sendOutput(adapter, "console", nox_stringify(vm, -1, NULL));
            sendOutput(adapter, "console", "\n");
        }
        nox_set_top(vm, top);
        free(adapter->console.values[i]);
    }
    adapter->console.count = 0;
    adapter->errors = errors;
    return true;
}

/* Requests (Command pattern: `requests` names the function of each) */

// A handler leaves the body of its answer on top of the channel's stack
// (nothing for none) and returns NULL, or why it refuses.
typedef const char *(*Handler)(Adapter *adapter);

// What the adapter can do, as initialize answers.
static const char *const ABILITIES =
    "{\"supportsConfigurationDoneRequest\":true,"
    "\"supportsEvaluateForHovers\":true,"
    "\"supportsConditionalBreakpoints\":true,"
    "\"supportsHitConditionalBreakpoints\":true,"
    "\"supportsLogPoints\":true,"
    "\"supportsSetVariable\":true,"
    "\"exceptionBreakpointFilters\":[{\"filter\":\"uncaught\",\"label\":\"Uncaught Errors\","
    "\"description\":\"Stop where an error that no try catches is raised\",\"default\":true}]}";

static const char *initialize(Adapter *adapter) {
    decodeMessage(&adapter->channel, ABILITIES);
    setBool(adapter->channel.vm, "supportsStepBack", adapter->runner->back != NULL);
    return NULL;
}

static const char *launch(Adapter *adapter) {
    NoxVM *vm = adapter->channel.vm;
    if (adapter->program != NULL) {
        return "Launched already";
    }
    adapter->program = stringField(vm, ARGUMENTS, "program");
    if (adapter->program == NULL) {
        return "Name the script to debug: \"program\" in launch.json.";
    }
    adapter->stopOnEntry = boolField(vm, ARGUMENTS, "stopOnEntry", false);
    adapter->test = stringField(vm, ARGUMENTS, "test");
    adapter->arguments = stringsField(vm, ARGUMENTS, "args", &adapter->argumentCount);
    adapter->libraries = stringsField(vm, ARGUMENTS, "libraries", &adapter->libraryCount);
    setModuleDirectory(adapter->program);
    scriptName(adapter->program, adapter->name, sizeof(adapter->name));
    adapter->launched = true;
    return NULL;
}

static const char *configurationDone(Adapter *adapter) {
    adapter->configured = true;
    return NULL;
}

// The editor's exception filters: "uncaught" stops at errors no try
// catches.
static const char *setExceptionBreakpoints(Adapter *adapter) {
    int count;
    char **filters = stringsField(adapter->channel.vm, ARGUMENTS, "filters", &count);
    adapter->errors = false;
    for (int i = 0; i < count; i++) {
        adapter->errors = adapter->errors || strcmp(filters[i], "uncaught") == 0;
    }
    freeStrings(filters, count);
    return NULL;
}

// The condition, hit condition and log message of the SourceBreakpoint on
// top as the options of the debugger's `break`, to free. A hit condition
// "N" (or ">= N") stops from the Nth time on, "% N" at every Nth.
static char *optionsOf(NoxVM *vm) {
    char *condition = stringField(vm, -1, "condition");
    char *hits = stringField(vm, -1, "hitCondition");
    char *log = stringField(vm, -1, "logMessage");
    char *options = copyText("", 0);
    const char *count = hits != NULL ? hits + strcspn(hits, "0123456789") : "";
    if (*count != '\0') {
        appendText(&options, " %s %d", strchr(hits, '%') != NULL ? "every" : "after", atoi(count));
    }
    if (condition != NULL && condition[strspn(condition, " \t")] != '\0') {
        appendText(&options, " if %s", condition);
    }
    if (log != NULL && log[0] != '\0') {
        appendText(&options, " log %s", log);
    }
    free(condition);
    free(hits);
    free(log);
    return options;
}

// Lets go of the breakpoints in the file at [path] (NULL: in any).
static void forgetBreakpoints(Adapter *adapter, const char *path) {
    int kept = 0;
    for (int i = 0; i < adapter->breakpoints.count; i++) {
        Breakpoint breakpoint = adapter->breakpoints.values[i];
        if (path != NULL && !samePath(breakpoint.path, path)) {
            adapter->breakpoints.values[kept++] = breakpoint;
        } else {
            free(breakpoint.path);
            free(breakpoint.options);
        }
    }
    adapter->breakpoints.count = kept;
}

// The breakpoints of a file, all of them, in place of those it had.
static const char *setBreakpoints(Adapter *adapter) {
    NoxVM *vm = adapter->channel.vm;
    nox_get_field(vm, ARGUMENTS, "source");
    char *path = stringField(vm, -1, "path");
    nox_pop(vm, 1);
    if (path == NULL) {
        return "No source path";
    }
    forgetBreakpoints(adapter, path);
    nox_new_map(vm);  // The body.
    nox_new_list(vm);
    nox_get_field(vm, ARGUMENTS, "breakpoints");
    for (int i = 0; i < nox_len(vm, -1); i++) {
        pushItem(vm, i);
        Breakpoint *breakpoint = ADD(Breakpoint, adapter->breakpoints);
        breakpoint->path = copyText(path, strlen(path));
        breakpoint->line = numberField(vm, -1, "line");
        breakpoint->options = optionsOf(vm);
        nox_pop(vm, 1);
        nox_new_map(vm);
        setBool(vm, "verified", true);
        setNumber(vm, "line", breakpoint->line);
        nox_append(vm, -3);
    }
    nox_pop(vm, 1);
    nox_set_field(vm, -2, "breakpoints");
    free(path);
    if (adapter->stopped) {
        postBreakpoints(adapter);  // At once,
    } else if (adapter->running) {
        adapter->refresh = true;  // when the running script is next asked (pollEditor),
    }                             // or at the first stop.
    return NULL;
}

static const char *threads(Adapter *adapter) {
    NoxVM *vm = adapter->channel.vm;
    nox_new_map(vm);
    nox_new_list(vm);
    nox_new_map(vm);
    setNumber(vm, "id", 1);
    setString(vm, "name", "main");
    nox_append(vm, -2);
    nox_set_field(vm, -2, "threads");
    return NULL;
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

static const char *stackTrace(Adapter *adapter) {
    NoxVM *vm = adapter->channel.vm;
    nox_new_map(vm);
    nox_new_list(vm);
    NoxFrame frame;
    int level = 0;
    for (; adapter->script != NULL && nox_get_frame(adapter->script, level, &frame); level++) {
        char *name = frame.start == 0 ? formatText("top level of %s", frame.module) : formatText("%s", frame.function);
        nox_new_map(vm);
        setNumber(vm, "id", level);
        setString(vm, "name", name);
        pushSource(adapter, frame.module);
        nox_set_field(vm, -2, "source");
        setNumber(vm, "line", frame.line);
        setNumber(vm, "column", 1);
        nox_append(vm, -2);
        free(name);
    }
    nox_set_field(vm, -2, "stackFrames");
    setNumber(vm, "totalFrames", level);
    return NULL;
}

static const char *scopes(Adapter *adapter) {
    NoxVM *vm = adapter->channel.vm;
    int level = numberField(vm, ARGUMENTS, "frameId");
    nox_new_map(vm);
    nox_new_list(vm);
    nox_new_map(vm);
    setString(vm, "name", "Locals");
    setNumber(vm, "variablesReference", level + 1);  // 0 means none.
    setBool(vm, "expensive", false);
    nox_append(vm, -2);
    nox_set_field(vm, -2, "scopes");
    return NULL;
}

// Shows the value on top of the script's stack (popped) in the map on top
// of the channel's: its text as [field], and the reference by which a list
// or map with something in it is looked into (0: nothing is).
static void setShown(Adapter *adapter, const char *field) {
    NoxVM *vm = adapter->channel.vm;
    NoxVM *script = adapter->script;
    size_t length;
    const char *text = nox_debug_show(script, -1, &length);
    nox_push_lstring(vm, text, length);
    nox_set_field(vm, -2, field);
    nox_pop(script, 1);
    int reference = 0;
    if ((nox_is_list(script, -1) || nox_is_map(script, -1)) && nox_len(script, -1) > 0) {
        *ADD(NoxHandle *, adapter->values) = nox_ref(script, -1);
        reference = VALUES + adapter->values.count - 1;
    }
    setNumber(vm, "variablesReference", reference);
    nox_pop(script, 1);
}

// Adds to the list on top of the channel's stack a variable named [name]
// whose value is on top of the script's stack (popped).
static void addVariable(Adapter *adapter, const char *name) {
    NoxVM *vm = adapter->channel.vm;
    nox_new_map(vm);
    setString(vm, "name", name);
    setShown(adapter, "value");
    nox_append(vm, -2);
}

// The items of a list or map shown: [index], or the key.
static void addItems(Adapter *adapter, NoxHandle *value) {
    NoxVM *script = adapter->script;
    int top = nox_get_top(script);
    nox_push_ref(script, value);
    nox_push_nil(script);
    for (int i = 0; i < MAX_ITEMS && nox_next(script, -2); i++) {
        const char *key = nox_debug_show(script, -2, NULL);
        char *name = nox_is_string(script, -3) ? formatText("%s", key) : formatText("[%s]", key);
        nox_pop(script, 1);
        addVariable(adapter, name);  // Pops the item; its key stays for the next.
        free(name);
    }
    nox_set_top(script, top);
}

// The list or map a variablesReference stands for, or NULL.
static NoxHandle *valueShown(const Adapter *adapter, int reference) {
    int i = reference - VALUES;
    return i >= 0 && i < adapter->values.count ? adapter->values.values[i] : NULL;
}

static const char *variables(Adapter *adapter) {
    NoxVM *vm = adapter->channel.vm;
    int reference = numberField(vm, ARGUMENTS, "variablesReference");
    NoxHandle *value = valueShown(adapter, reference);
    nox_new_map(vm);
    nox_new_list(vm);
    if (value != NULL) {
        addItems(adapter, value);
    } else if (adapter->script != NULL && reference > 0) {
        const char *local;
        for (int i = 0; (local = nox_get_local(adapter->script, reference - 1, i)) != NULL; i++) {
            addVariable(adapter, local);
        }
    }
    nox_set_field(vm, -2, "variables");
    return NULL;
}

// Pops the value on top of the script's stack into variable [name] of what
// [reference] shows: a function's locals, or a list's or map's items.
static bool storeVariable(Adapter *adapter, int reference, const char *name) {
    NoxVM *script = adapter->script;
    NoxHandle *shown = valueShown(adapter, reference);
    int value = nox_get_top(script);
    bool stored = false;
    if (shown != NULL) {
        nox_push_ref(script, shown);
        bool list = nox_is_list(script, -1);
        if (list == (name[0] == '[')) {  // (A key that is no name cannot be set.)
            if (list) {
                nox_push_number(script, atoi(name + 1));
            } else {
                nox_push_string(script, name);
            }
            nox_push_value(script, value);
            stored = nox_set_index(script, value + 1);
        }
    } else {
        const char *local;
        for (int i = 0; !stored && (local = nox_get_local(script, reference - 1, i)) != NULL; i++) {
            bool found = strcmp(local, name) == 0;
            nox_pop(script, 1);
            if (found) {
                nox_push_value(script, value);
                stored = nox_set_local(script, reference - 1, i);
            }
        }
    }
    nox_set_top(script, value - 1);
    return stored;
}

// Why a watch expression cannot be worked out: from the top of the script's
// stack (popped), kept on the channel's until it is told.
static const char *whyNot(Adapter *adapter) {
    NoxVM *vm = adapter->channel.vm;
    nox_push_string(vm, nox_to_string(adapter->script, -1, NULL));
    nox_pop(adapter->script, 1);
    return nox_to_string(vm, -1, NULL);
}

// setVariable: a variable shown gets the value of a watch expression
// typed for it (`12`, `"goblin"`, `hp * 2`).
static const char *setVariable(Adapter *adapter) {
    NoxVM *vm = adapter->channel.vm;
    int reference = numberField(vm, ARGUMENTS, "variablesReference");
    char *name = stringField(vm, ARGUMENTS, "name");
    char *value = stringField(vm, ARGUMENTS, "value");
    int level = reference > 0 && reference < VALUES ? reference - 1 : 0;
    const char *why = NULL;
    if (name == NULL || value == NULL || !adapter->stopped) {
        why = "Not stopped";
    } else if (!nox_debug_watch(adapter->script, level, value)) {
        why = whyNot(adapter);
    } else {
        nox_push_value(adapter->script, -1);  // One to keep, one to show.
        if (storeVariable(adapter, reference, name)) {
            nox_new_map(vm);
            setShown(adapter, "value");
        } else {
            nox_pop(adapter->script, 1);
            why = "That cannot be set";
        }
    }
    free(name);
    free(value);
    return why;
}

// A watch or the pointer resting on a name shows a watch expression
// (nox_debug_watch: hero.hp, items[2], #list). In the debug console, the
// same while stopped, its value the answer; a line that is no expression
// is a command of the debugger (help lists them), its answer shown there.
static const char *evaluate(Adapter *adapter) {
    NoxVM *vm = adapter->channel.vm;
    char *expression = stringField(vm, ARGUMENTS, "expression");
    char *context = stringField(vm, ARGUMENTS, "context");
    int level = numberField(vm, ARGUMENTS, "frameId");
    bool typed = context != NULL && strcmp(context, "repl") == 0;
    bool later = typed && adapter->running && !adapter->stopped && adapter->runner->console;
    const char *why = NULL;
    if (expression == NULL || (!adapter->stopped && !later)) {
        why = "Not stopped";
    } else if (!later && nox_debug_watch(adapter->script, level < 0 ? 0 : level, expression)) {
        nox_new_map(vm);
        setShown(adapter, "result");
    } else if (typed) {
        // What it comes to is said once it has run: between two frames
        // (runConsole), or as a command of the debugger (where, break 12,
        // help).
        if (later) {
            *ADD(char *, adapter->console) = copyText(expression, strlen(expression));
        } else {
            nox_pop(adapter->script, 1);  // Why it is no expression.
            // (An empty line would be the debugger's last command again.)
            if (expression[strspn(expression, " \t\r\n")] != '\0') {
                post(adapter, expression);
                adapter->echo = true;
            }
        }
        nox_new_map(vm);
        setString(vm, "result", "");
        setNumber(vm, "variablesReference", 0);
    } else {
        why = whyNot(adapter);
    }
    free(expression);
    free(context);
    return why;
}

// The script goes on by a command of the debugger.
static const char *goOn(Adapter *adapter, const char *command) {
    if (adapter->stopped) {
        post(adapter, command);
    }
    nox_new_map(adapter->channel.vm);
    setBool(adapter->channel.vm, "allThreadsContinued", true);
    return NULL;
}

static const char *continueOn(Adapter *adapter) { return goOn(adapter, "continue"); }
static const char *stepOver(Adapter *adapter) { return goOn(adapter, "next"); }
static const char *stepIn(Adapter *adapter) { return goOn(adapter, "step"); }
static const char *stepOut(Adapter *adapter) { return goOn(adapter, "out"); }

// Step Back: the script runs on without its breakpoints to the end of its
// frame, where runConsole goes back (DapRunner.back).
static const char *stepBack(Adapter *adapter) {
    if (adapter->stopped && adapter->runner->back != NULL && adapter->runner->console && adapter->test == NULL) {
        adapter->backAsked = true;
        post(adapter, "delete");
        post(adapter, "continue");
    }
    return NULL;
}

// Stops the running script where it is, the next time it is asked
// (pollEditor).
static const char *pause(Adapter *adapter) {
    adapter->pausing = adapter->running && !adapter->stopped;
    return NULL;
}

// Ends the session; a script that is stopped is stopped for good.
static const char *disconnect(Adapter *adapter) {
    if (adapter->stopped) {
        post(adapter, "quit");
    }
    adapter->done = true;
    return NULL;
}

// Each request of the protocol is a row, a name and the function that
// handles it.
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
    {"continue", continueOn},
    {"next", stepOver},
    {"stepIn", stepIn},
    {"stepOut", stepOut},
    {"stepBack", stepBack},
    {"pause", pause},
    {"disconnect", disconnect},
    {"terminate", disconnect},
};

/* The loop */

// Handles one message: decoded, then given to the handler of its command,
// and answered.
static void handle(Adapter *adapter, const char *body) {
    NoxVM *vm = adapter->channel.vm;
    char *command = decodeMessage(&adapter->channel, body) ? stringField(vm, REQUEST, "command") : NULL;
    if (command != NULL) {
        nox_get_field(vm, REQUEST, "arguments");
        const char *why = "Not supported";
        for (size_t i = 0; i < sizeof(requests) / sizeof(requests[0]); i++) {
            if (strcmp(requests[i].command, command) == 0) {
                why = requests[i].handle(adapter);
            }
        }
        respond(adapter, why);
        if (strcmp(command, "initialize") == 0) {
            nox_push_nil(vm);
            sendEvent(adapter, "initialized");  // Now it may set its breakpoints.
        }
    }
    free(command);
    nox_set_top(vm, 0);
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
        if (adapter.launched && adapter.configured) {
            adapter.launched = false;
            runScript(&adapter);
        }
    }
    closeChannel(&adapter.channel);
    nox_free(vm);
    free(adapter.program);
    free(adapter.test);
    freeStrings(adapter.arguments, adapter.argumentCount);
    freeStrings(adapter.libraries, adapter.libraryCount);
    freeStrings(adapter.console.values, adapter.console.count);
    for (int i = adapter.taken; i < adapter.commands.count; i++) {
        free(adapter.commands.values[i]);
    }
    free(adapter.commands.values);
    forgetBreakpoints(&adapter, NULL);
    free(adapter.breakpoints.values);
    free(adapter.values.values);
    return 0;
}
