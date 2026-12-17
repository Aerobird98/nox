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
 * Only one thread reads: while the script runs, the editor's messages wait
 * until it stops (pausing a running script is not offered).
 */

#include "dap.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "nox.h"
#include "protocol.h"

#define QUEUE_SIZE 128
#define LINE_SIZE  300  // "break", a module name and a line.

typedef struct {
    char *path;
    int line;
} Breakpoint;

typedef struct {
    Channel channel;  // Reads and writes the messages.
    int seq;          // The number of the last message sent.

    // What the editor asked to launch.
    char *program;
    char **arguments;
    int argumentCount;
    bool stopOnEntry;

    Breakpoint *breakpoints;
    int breakpointCount;
    int breakpointCapacity;

    NoxVM *script;    // The VM the script runs in, while it does.
    char name[256];   // The script's name in its VM.
    bool stopped;     // The debugger waits for commands.
    bool started;     // It has stopped once: the first stop is the entry.
    const char *reason;  // Why it stops next: "step", else "breakpoint".
    bool echo;        // What the debugger says goes to the editor's console.

    char queue[QUEUE_SIZE][LINE_SIZE];
    int head;
    int count;

    bool done;        // The editor said to disconnect.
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

// The module a file is to the script: the script itself, or the module of
// its folder that `import` names with dots. False for another file.
static bool moduleOfPath(Adapter *adapter, const char *path, char *out, size_t size) {
    if (adapter->program != NULL && samePath(path, adapter->program)) {
        snprintf(out, size, "%s", adapter->name);
        return true;
    }
    const char *folder = moduleFolder();
    size_t length = strlen(folder);
    char start[NOX_PATH_MAX];
    snprintf(start, sizeof(start), "%.*s", (int)(strlen(path) < length ? strlen(path) : length), path);
    size_t pathLength = strlen(path);
    if (!samePath(start, folder) || pathLength < length + 5 || strcmp(path + pathLength - 4, ".nox") != 0) {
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

// Has the debugger's breakpoints made anew from the editor's.
static void postBreakpoints(Adapter *adapter) {
    post(adapter, "delete");
    for (int i = 0; i < adapter->breakpointCount; i++) {
        char module[256];
        if (moduleOfPath(adapter, adapter->breakpoints[i].path, module, sizeof(module))) {
            char command[LINE_SIZE];
            snprintf(command, sizeof(command), "break %s:%d", module, adapter->breakpoints[i].line);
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

// The debugger's read function: the next command of the queue. With none,
// the script is stopped: the editor is told, and its messages are read
// until one posts a command.
static bool readCommand(NoxVM *vm, char *line, size_t size, void *data) {
    (void)vm;
    Adapter *adapter = (Adapter *)data;
    adapter->echo = false;
    if (!adapter->started) {
        // The first stop, at the first line: the breakpoints, then on
        // unless the editor wants to stop at the entry.
        adapter->started = true;
        postBreakpoints(adapter);
        if (!adapter->stopOnEntry) {
            resume(adapter, "continue", "breakpoint");
        } else {
            adapter->reason = "entry";
        }
    }
    while (adapter->count == 0) {
        if (!adapter->stopped) {
            adapter->stopped = true;
            NoxVM *channel = adapter->channel.vm;
            nox_new_map(channel);
            setString(channel, "reason", adapter->reason);
            setNumber(channel, "threadId", 1);
            sendEvent(adapter, "stopped");
        }
        serve(adapter);
        if (adapter->done && adapter->count == 0) {
            return false;
        }
    }
    const char *next = adapter->queue[adapter->head];
    adapter->head = (adapter->head + 1) % QUEUE_SIZE;
    adapter->count--;
    if (strcmp(next, "continue") == 0 || strcmp(next, "next") == 0 || strcmp(next, "step") == 0 ||
        strcmp(next, "out") == 0 || strcmp(next, "quit") == 0) {
        adapter->stopped = false;
    }
    snprintf(line, size, "%s", next);
    return true;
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

/* The script's VM */

static Adapter *running;  // The adapter whose script runs: its output goes there.

static void writeScript(NoxVM *vm, const char *text) {
    (void)vm;
    sendOutput(running, "stdout", text);
}

static void reportScript(NoxVM *vm, NoxErrorType type, const char *chunk, int line, const char *message) {
    (void)vm;
    char text[1024];
    nox_format_error(text, sizeof(text), type, chunk, line, message);
    sendOutput(running, "stderr", text);
}

// Runs the launched script to its end under the debugger.
static void runScript(Adapter *adapter) {
    char *source = tryReadFile(adapter->program);
    if (source == NULL) {
        char text[NOX_PATH_MAX + 64];
        snprintf(text, sizeof(text), "Could not open file '%s'.\n", adapter->program);
        sendOutput(adapter, "stderr", text);
    }
    int code = 74;  // EX_IOERR, as the command.
    if (source != NULL) {
        NoxConfig config;
        nox_init_config(&config);
        config.load = loadModule;
        config.write = writeScript;
        config.error = reportScript;
        adapter->script = nox_new(&config);
        if (adapter->script == NULL) {
            free(source);
            return;
        }
        running = adapter;
        openLibraries(adapter->script);
        setArguments(adapter->script, adapter->argumentCount, (const char **)adapter->arguments);
        setModuleDirectory(adapter->program);
        scriptName(adapter->program, adapter->name, sizeof(adapter->name));
        NoxDebugIO io = {readCommand, writeSaid, adapter};
        nox_debug_attach(adapter->script, &io);
        code = runSource(adapter->script, adapter->name, source);
        free(source);
        nox_free(adapter->script);
        adapter->script = NULL;
    }
    NoxVM *vm = adapter->channel.vm;
    nox_new_map(vm);
    setNumber(vm, "exitCode", code);
    sendEvent(adapter, "exited");
    nox_push_nil(vm);
    sendEvent(adapter, "terminated");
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
    if (nox_get_field(vm, arguments, "args") == NOX_TYPE_LIST) {
        int count = (int)nox_len(vm, -1);
        adapter->arguments = (char **)calloc((size_t)count + 1, sizeof(char *));
        for (int i = 0; adapter->arguments != NULL && i < count; i++) {
            nox_push_number(vm, i);
            nox_get_index(vm, -2);
            const char *text = nox_stringify(vm, -1, NULL);
            adapter->arguments[adapter->argumentCount++] = copyText(text, strlen(text));
            nox_pop(vm, 2);
        }
    }
    nox_pop(vm, 1);
    setModuleDirectory(adapter->program);
    scriptName(adapter->program, adapter->name, sizeof(adapter->name));
    nox_push_nil(vm);
    respond(adapter, request, NULL);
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
            nox_pop(vm, 1);
            if (line <= 0) {
                continue;
            }
            adapter->breakpoints = (Breakpoint *)grow(adapter->breakpoints, &adapter->breakpointCapacity,
                                                      adapter->breakpointCount, sizeof(Breakpoint));
            adapter->breakpoints[adapter->breakpointCount].path = copyText(path, strlen(path));
            adapter->breakpoints[adapter->breakpointCount++].line = line;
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
        postBreakpoints(adapter);  // At once; else at the first stop.
    }
    respond(adapter, request, NULL);
}

static void configurationDone(Adapter *adapter, int request, int arguments) {
    (void)arguments;
    nox_push_nil(adapter->channel.vm);
    respond(adapter, request, NULL);
    if (adapter->program != NULL && adapter->script == NULL) {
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
    if (strcmp(module, adapter->name) == 0) {
        setString(vm, "path", adapter->program);
    } else if (moduleFile(module, path, sizeof(path))) {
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

// Pushes a value of the script's, on top of its stack, as text (left there).
static void pushShown(Adapter *adapter) {
    const char *text = nox_stringify(adapter->script, -1, NULL);
    nox_push_string(adapter->channel.vm, text);
    nox_pop(adapter->script, 1);
}

static void variables(Adapter *adapter, int request, int arguments) {
    NoxVM *vm = adapter->channel.vm;
    int level = numberField(vm, arguments, "variablesReference") - 1;
    nox_new_map(vm);
    nox_new_list(vm);
    for (int i = 0; adapter->script != NULL && level >= 0; i++) {
        const char *name = nox_get_local(adapter->script, level, i);
        if (name == NULL) {
            break;
        }
        nox_new_map(vm);
        setString(vm, "name", name);
        pushShown(adapter);
        nox_set_field(vm, -2, "value");
        setNumber(vm, "variablesReference", 0);
        nox_append(vm, -2);
        nox_pop(adapter->script, 1);
    }
    nox_set_field(vm, -2, "variables");
    respond(adapter, request, NULL);
}

// Pushes onto the script's stack the variable [name] of the function
// [level] calls up, or the global; false if there is none.
static bool findVariable(Adapter *adapter, int level, const char *name) {
    NoxVM *script = adapter->script;
    for (int i = 0;; i++) {
        const char *local = nox_get_local(script, level, i);
        if (local == NULL) {
            break;
        }
        if (strcmp(local, name) == 0) {
            return true;
        }
        nox_pop(script, 1);
    }
    if (nox_get_global(script, name) != NOX_TYPE_NIL) {
        return true;
    }
    nox_pop(script, 1);
    return false;
}

// A watch or the pointer resting on a name shows a variable. In the debug
// console, a line is a command of the debugger (help lists them), its
// answer shown there.
static void evaluate(Adapter *adapter, int request, int arguments) {
    NoxVM *vm = adapter->channel.vm;
    char *expression = stringField(vm, arguments, "expression");
    char *context = stringField(vm, arguments, "context");
    int level = numberField(vm, arguments, "frameId");
    if (level < 0) {
        level = 0;
    }
    if (expression == NULL || adapter->script == NULL || !adapter->stopped) {
        nox_push_nil(vm);
        respond(adapter, request, "Not stopped");
    } else if (context != NULL && strcmp(context, "repl") == 0) {
        post(adapter, expression);
        adapter->echo = true;
        nox_new_map(vm);
        setString(vm, "result", "");
        setNumber(vm, "variablesReference", 0);
        respond(adapter, request, NULL);
    } else if (findVariable(adapter, level, expression)) {
        nox_new_map(vm);
        pushShown(adapter);
        nox_set_field(vm, -2, "result");
        setNumber(vm, "variablesReference", 0);
        respond(adapter, request, NULL);
    } else {
        nox_push_nil(vm);
        respond(adapter, request, "No such variable here");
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

// Ends the session; a script that is stopped is stopped for good.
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
    {"configurationDone", configurationDone},
    {"threads", threads},
    {"stackTrace", stackTrace},
    {"scopes", scopes},
    {"variables", variables},
    {"evaluate", evaluate},
    {"continue", continueRequest},
    {"next", nextRequest},
    {"stepIn", stepIn},
    {"stepOut", stepOut},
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

int runDebugAdapter(void) {
    Adapter adapter;
    memset(&adapter, 0, sizeof(adapter));
    adapter.reason = "breakpoint";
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
    for (int i = 0; i < adapter.argumentCount; i++) {
        free(adapter.arguments[i]);
    }
    free(adapter.arguments);
    for (int i = 0; i < adapter.breakpointCount; i++) {
        free(adapter.breakpoints[i].path);
    }
    free(adapter.breakpoints);
    return 0;
}
