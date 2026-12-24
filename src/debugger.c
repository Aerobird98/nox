/* The debugger, and the debug module scripts call it with. A host attaches
   it with nox_debug_attach and gives it a way to read the commands of
   whoever debugs (a terminal, an editor); it stops the script at its first
   line, at the breakpoints set, where the script calls debug.break() and
   where an error that no try catches is raised,
   and lets them look at the stack and the variables and walk on a line or
   a function at a time. What it says goes to the host's write function,
   or through nox_print. */

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "debugger.h"
#include "lexer.h"
#include "memory.h"
#include "number.h"
#include "vm.h"

#define MAX_BREAKPOINTS 64
#define LINE_SIZE       600  // A command: a breakpoint with a condition and a log text fits.
#define POLL_LINES      1000  // How often io.poll is asked whether to pause.

// How the script goes on when the debugger lets it.
typedef enum {
    GO_ON,     // Until a breakpoint or debug.break().
    GO_STEP,   // To the next line, wherever it is.
    GO_NEXT,   // To the next line of this function or a caller.
    GO_OUT,    // To the next line of a caller.
} Going;

#define CONDITION_SIZE 128

typedef struct {
    char module[64];
    int line;
    char condition[CONDITION_SIZE];  // A watch expression it stops only when true at; "" for none.
    char log[CONDITION_SIZE];        // Said instead of stopping, `{watch}` worked out in it; "" for none.
    int after;   // It stops from this hit on (0 or 1: from the first) ...
    int every;   // ... and then only at every this many (0 or 1: each).
    int hits;    // How often the script came to it.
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

// Written on the public API, the hook of nox_set_hook above all, but for
// its state, which hangs on the VM like the profiler's: the hook is called
// at every statement and gets nothing but the VM.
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

// How many functions are running: those of the running fiber and of the
// fibers waiting for it, so that `next` over a call that resumes a fiber
// does not stop in it.
static int depthOf(NoxVM *vm) {
    int depth = vm->exec.frameCount;
    for (ObjFiber *fiber = vm->fiber; fiber != NULL; fiber = fiber->caller) {
        depth += fiber->caller != NULL ? fiber->caller->state.frameCount : vm->mainState.frameCount;
    }
    return depth;
}

// Text into a buffer that cuts what does not fit, with no allocation and
// no stdio, so that a crash handler can use it (nox_where).
typedef struct {
    char *out;
    size_t size;
    size_t length;
} CutText;

static void cutPut(CutText *text, const char *chars) {
    for (; *chars != '\0' && text->length + 1 < text->size; chars++) {
        text->out[text->length++] = *chars;
    }
    if (text->size > 0) {
        text->out[text->length] = '\0';
    }
}

static void cutPutNumber(CutText *text, int number) {
    char digits[16];
    int count = 0;
    unsigned value = number < 0 ? 0u - (unsigned)number : (unsigned)number;
    do {
        digits[sizeof(digits) - 2 - count++] = (char)('0' + value % 10);
        value /= 10;
    } while (value > 0);
    if (number < 0) {
        digits[sizeof(digits) - 2 - count++] = '-';
    }
    digits[sizeof(digits) - 1] = '\0';
    cutPut(text, digits + sizeof(digits) - 1 - count);
}

// A running function in a line of text: "top level of MODULE, line N" or
// "FUNCTION (MODULE:START), line N".
static void describeFrame(CutText *text, const NoxFrame *frame) {
    if (frame->start == 0) {
        cutPut(text, "top level of ");
        cutPut(text, frame->module);
    } else {
        cutPut(text, frame->function);
        cutPut(text, " (");
        cutPut(text, frame->module);
        cutPut(text, ":");
        cutPutNumber(text, frame->start);
        cutPut(text, ")");
    }
    cutPut(text, ", line ");
    cutPutNumber(text, frame->line);
    cutPut(text, "\n");
}

size_t nox_where(NoxVM *vm, char *out, size_t size) {
    CutText text = {out, size, 0};
    cutPut(&text, "");
    NoxFrame frame;
    for (int level = 0; nox_get_frame(vm, level, &frame); level++) {
        describeFrame(&text, &frame);
    }
    return text.length;
}

static void sayFrame(NoxVM *vm, int level, const NoxFrame *frame) {
    char chars[256];
    CutText text = {chars, sizeof(chars), 0};
    describeFrame(&text, frame);
    say(vm, "#%d %s", level, chars);
}

static void debugHook(NoxVM *vm, int event, int line);

// The hook hears of every line only while it has something to stop at
// there: a script going on with no breakpoints runs at full speed. Errors
// no try catches it always hears of.
static void setHook(NoxVM *vm, Debugger *debugger) {
    bool lines = debugger->going != GO_ON || debugger->breakpointCount > 0 || debugger->io.poll != NULL;
    nox_set_hook(vm, debugHook, NOX_HOOK_ERROR | (lines ? NOX_HOOK_LINE : 0));
}

/* Watch expressions (Interpreter pattern): what `print`, a breakpoint's
   condition and a log message read. A small part of Nox's expressions,
   read with the lexer and worked out on the stack, so that the hook runs
   no script: names (a local variable of the frame looked at, else a
   global), numbers, strings, true, false, nil, `.field`, `[index]`, `#`,
   `-`, `not`, `+ - * / %`, comparisons, `and` and `or`. Nothing is called:
   no function, no operator of a class. */

typedef struct {
    NoxVM *vm;
    int level;
    Lexer lexer;
    Token current;
    char error[96];
} Watch;

static void watchAdvance(Watch *watch) { watch->current = noxLexToken(&watch->lexer); }

static bool watchMatch(Watch *watch, TokenType type) {
    if (watch->current.type != type) {
        return false;
    }
    watchAdvance(watch);
    return true;
}

static bool watchFail(Watch *watch, const char *format, const Token *token) {
    if (watch->error[0] == '\0') {
        snprintf(watch->error, sizeof(watch->error), format, token != NULL ? token->length : 0,
                 token != NULL ? token->chars : "");
    }
    return false;
}

// The two values on top become the one on top. The API has no way to drop
// a value below another, so the stack of the VM is used here (and for ==).
static void watchCollapse(NoxVM *vm) {
    vm->exec.stackTop[-2] = vm->exec.stackTop[-1];
    vm->exec.stackTop--;
}

// Pushes the variable [name] of frame [level]: a local, else a global.
static bool pushVariable(NoxVM *vm, int level, const char *name) {
    for (int index = 0;; index++) {
        const char *local = nox_get_local(vm, level, index);
        if (local == NULL) {
            break;
        }
        if (strcmp(local, name) == 0) {
            return true;
        }
        nox_pop(vm, 1);
    }
    if (nox_get_global(vm, name) != NOX_TYPE_NIL) {
        return true;
    }
    nox_pop(vm, 1);
    return false;
}

static bool watchOr(Watch *watch, bool live);

// Each leaves one value on top: nil where it is not [live] (the side of an
// `and` or `or` not looked at), which is read but not worked out.
static bool watchPrimary(Watch *watch, bool live) {
    NoxVM *vm = watch->vm;
    Token token = watch->current;
    watchAdvance(watch);
    switch (token.type) {
        case TOKEN_NUMBER: {
            char text[64];
            snprintf(text, sizeof(text), "%.*s", token.length < 63 ? token.length : 63, token.chars);
            nox_push_number(vm, noxStringToNumber(text, NULL));
            return true;
        }
        case TOKEN_STRING:
            nox_push_lstring(vm, token.chars + 1, (size_t)(token.length - 2));
            return true;
        case TOKEN_TRUE:
        case TOKEN_FALSE:
            nox_push_bool(vm, token.type == TOKEN_TRUE);
            return true;
        case TOKEN_NIL:
            nox_push_nil(vm);
            return true;
        case TOKEN_LEFT_PAREN:
            if (!watchOr(watch, live)) {
                return false;
            }
            return watchMatch(watch, TOKEN_RIGHT_PAREN) || watchFail(watch, "Expect ')'.%.*s", NULL);
        case TOKEN_IDENTIFIER: {
            char name[64];
            snprintf(name, sizeof(name), "%.*s", token.length < 63 ? token.length : 63, token.chars);
            if (!live) {
                nox_push_nil(vm);
                return true;
            }
            return pushVariable(vm, watch->level, name) || watchFail(watch, "No variable '%.*s' here.", &token);
        }
        default:
            return watchFail(watch, "Cannot watch '%.*s'.", &token);
    }
}

static bool watchPostfix(Watch *watch, bool live) {
    NoxVM *vm = watch->vm;
    if (!watchPrimary(watch, live)) {
        return false;
    }
    for (;;) {
        if (watchMatch(watch, TOKEN_DOT)) {
            Token name = watch->current;
            if (!watchMatch(watch, TOKEN_IDENTIFIER)) {
                return watchFail(watch, "Expect a name after '.'.%.*s", NULL);
            }
            if (live) {
                char field[64];
                snprintf(field, sizeof(field), "%.*s", name.length < 63 ? name.length : 63, name.chars);
                if (!nox_is_map(vm, -1)) {
                    return watchFail(watch, "No field '%.*s' here: not a map or an object.", &name);
                }
                nox_get_field(vm, -1, field);
                watchCollapse(vm);
            }
        } else if (watchMatch(watch, TOKEN_LEFT_BRACKET)) {
            if (!watchOr(watch, live)) {
                return false;
            }
            if (!watchMatch(watch, TOKEN_RIGHT_BRACKET)) {
                return watchFail(watch, "Expect ']'.%.*s", NULL);
            }
            if (live && !nox_get_index(vm, -2)) {
                return watchFail(watch, "Cannot index that.%.*s", NULL);
            }
            watchCollapse(vm);
        } else {
            return true;
        }
    }
}

static bool watchUnary(Watch *watch, bool live) {
    NoxVM *vm = watch->vm;
    Token op = watch->current;
    if (watchMatch(watch, TOKEN_MINUS) || watchMatch(watch, TOKEN_NOT) || watchMatch(watch, TOKEN_HASHTAG)) {
        if (!watchUnary(watch, live)) {
            return false;
        }
        if (!live) {
            return true;
        }
        if (op.type == TOKEN_NOT) {
            bool truth = nox_to_bool(vm, -1);
            nox_pop(vm, 1);
            nox_push_bool(vm, !truth);
        } else if (op.type == TOKEN_HASHTAG) {
            int length = nox_len(vm, -1);
            nox_pop(vm, 1);
            if (length < 0) {
                return watchFail(watch, "Only a string, a list or a map has a length.%.*s", NULL);
            }
            nox_push_number(vm, length);
        } else {
            if (!nox_is_number(vm, -1)) {
                return watchFail(watch, "Only a number can be negated.%.*s", NULL);
            }
            double number = nox_to_number(vm, -1);
            nox_pop(vm, 1);
            nox_push_number(vm, -number);
        }
        return true;
    }
    return watchPostfix(watch, live);
}

// The binary operators, tightest first; and the levels between them.
typedef enum { LEVEL_FACTOR, LEVEL_TERM, LEVEL_COMPARISON, LEVEL_AND, LEVEL_OR } WatchLevel;

static WatchLevel levelOf(TokenType type, bool *found) {
    *found = true;
    switch (type) {
        case TOKEN_STAR: case TOKEN_SLASH: case TOKEN_PERCENT: return LEVEL_FACTOR;
        case TOKEN_PLUS: case TOKEN_MINUS: return LEVEL_TERM;
        case TOKEN_EQUAL_EQUAL: case TOKEN_BANG_EQUAL: case TOKEN_LESS: case TOKEN_LESS_EQUAL:
        case TOKEN_GREATER: case TOKEN_GREATER_EQUAL: return LEVEL_COMPARISON;
        case TOKEN_AND: return LEVEL_AND;
        case TOKEN_OR: return LEVEL_OR;
        default: *found = false; return LEVEL_OR;
    }
}

// Works out [op] on the two values on top, leaving its result.
static bool watchApply(Watch *watch, const Token *op) {
    NoxVM *vm = watch->vm;
    if (op->type == TOKEN_EQUAL_EQUAL || op->type == TOKEN_BANG_EQUAL) {
        bool equal = noxValuesEqual(vm->exec.stackTop[-2], vm->exec.stackTop[-1]);
        nox_pop(vm, 2);
        nox_push_bool(vm, equal == (op->type == TOKEN_EQUAL_EQUAL));
        return true;
    }
    bool strings = nox_is_string(vm, -2) && nox_is_string(vm, -1);
    if (!strings && (!nox_is_number(vm, -2) || !nox_is_number(vm, -1))) {
        return watchFail(watch, "Operands of '%.*s' must be numbers.", op);
    }
    double a = strings ? strcmp(nox_to_string(vm, -2, NULL), nox_to_string(vm, -1, NULL)) : nox_to_number(vm, -2);
    double b = strings ? 0 : nox_to_number(vm, -1);
    nox_pop(vm, 2);
    switch (op->type) {
        case TOKEN_LESS: nox_push_bool(vm, a < b); return true;
        case TOKEN_LESS_EQUAL: nox_push_bool(vm, a <= b); return true;
        case TOKEN_GREATER: nox_push_bool(vm, a > b); return true;
        case TOKEN_GREATER_EQUAL: nox_push_bool(vm, a >= b); return true;
        default: break;
    }
    if (strings) {
        return watchFail(watch, "Operands of '%.*s' must be numbers.", op);
    }
    switch (op->type) {
        case TOKEN_PLUS: nox_push_number(vm, a + b); break;
        case TOKEN_MINUS: nox_push_number(vm, a - b); break;
        case TOKEN_STAR: nox_push_number(vm, a * b); break;
        case TOKEN_SLASH: nox_push_number(vm, a / b); break;
        default: nox_push_number(vm, a - b * floor(a / b)); break;  // Floored, as Nox's %.
    }
    return true;
}

// The operators of [level] and those tighter, left to right; `and` and `or`
// look at their right side only when the left does not decide.
static bool watchBinary(Watch *watch, WatchLevel level, bool live);

// An operand of the operators of [level]: what binds tighter.
static bool watchOperand(Watch *watch, WatchLevel level, bool live) {
    return level == LEVEL_FACTOR ? watchUnary(watch, live) : watchBinary(watch, (WatchLevel)(level - 1), live);
}

static bool watchBinary(Watch *watch, WatchLevel level, bool live) {
    NoxVM *vm = watch->vm;
    if (!watchOperand(watch, level, live)) {
        return false;
    }
    for (;;) {
        bool found;
        Token op = watch->current;
        if (levelOf(op.type, &found) != level || !found) {
            return true;
        }
        watchAdvance(watch);
        if (level == LEVEL_AND || level == LEVEL_OR) {
            bool truth = nox_to_bool(vm, -1);
            bool decided = live && (level == LEVEL_AND ? !truth : truth);
            if (!watchOperand(watch, level, live && !decided)) {
                return false;
            }
            if (decided || !live) {
                nox_pop(vm, 1);  // The left side stands.
            } else {
                watchCollapse(vm);
            }
        } else {
            if (!watchOperand(watch, level, live)) {
                return false;
            }
            if (!live) {
                nox_pop(vm, 1);
            } else if (!watchApply(watch, &op)) {
                return false;
            }
        }
    }
}

static bool watchOr(Watch *watch, bool live) { return watchBinary(watch, LEVEL_OR, live); }

// Pushes the value of watch expression [text] in frame [level]; else
// pushes nothing, says why in [error] and returns false.
static bool evaluate(NoxVM *vm, int level, const char *text, char *error, size_t size) {
    Watch watch;
    watch.vm = vm;
    watch.level = level;
    watch.error[0] = '\0';
    noxInitLexer(&watch.lexer, text);
    watchAdvance(&watch);
    int top = nox_get_top(vm);
    bool ok = nox_check_stack(vm, 64) && watchOr(&watch, true);
    if (ok && watch.current.type != TOKEN_EOF) {
        ok = watchFail(&watch, "Unexpected '%.*s'.", &watch.current);
    }
    if (!ok) {
        nox_set_top(vm, top);
        snprintf(error, size, "%s", watch.error[0] != '\0' ? watch.error : "Cannot watch that.");
        return false;
    }
    nox_set_top(vm, top + 1);
    return true;
}

bool nox_debug_watch(NoxVM *vm, int level, const char *expression) {
    char error[128];
    if (evaluate(vm, level, expression, error, sizeof(error))) {
        return true;
    }
    nox_push_string(vm, error);
    return false;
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

// print WATCH: the value of a watch expression in the frame looked at.
// cppcheck-suppress constParameterCallback
static bool commandPrint(NoxVM *vm, Debugger *debugger, const char *argument) {
    if (*argument == '\0') {
        say(vm, "Print what? Give a name, or an expression such as hero.hp * 2.\n");
        return false;
    }
    char error[128];
    if (evaluate(vm, debugger->level, argument, error, sizeof(error))) {
        say(vm, "%s = %s\n", argument, nox_stringify(vm, -1, NULL));
        nox_pop(vm, 2);  // The value and its string form.
    } else {
        say(vm, "%s\n", error);
    }
    return false;
}

static void sayBreakpoint(NoxVM *vm, int number, const Breakpoint *breakpoint) {
    char options[3 * CONDITION_SIZE];
    int length = 0;
    options[0] = '\0';
    if (breakpoint->after > 1) {
        length += snprintf(options + length, sizeof(options) - (size_t)length, " after %d", breakpoint->after);
    }
    if (breakpoint->every > 1) {
        length += snprintf(options + length, sizeof(options) - (size_t)length, " every %d", breakpoint->every);
    }
    if (breakpoint->condition[0] != '\0') {
        length += snprintf(options + length, sizeof(options) - (size_t)length, " if %s", breakpoint->condition);
    }
    if (breakpoint->log[0] != '\0') {
        snprintf(options + length, sizeof(options) - (size_t)length, " log %s", breakpoint->log);
    }
    say(vm, "%d: %s:%d%s\n", number, breakpoint->module, breakpoint->line, options);
}

static void listBreakpoints(NoxVM *vm, Debugger *debugger) {
    if (debugger->breakpointCount == 0) {
        say(vm, "No breakpoints.\n");
    }
    for (int i = 0; i < debugger->breakpointCount; i++) {
        sayBreakpoint(vm, i + 1, &debugger->breakpoints[i]);
    }
}

// Copies [text] up to [end] (or its end), without the blanks around it.
static void copyTrimmed(char *out, size_t size, const char *text, const char *end) {
    while (*text == ' ' || *text == '\t') {
        text++;
    }
    if (end == NULL) {
        end = text + strlen(text);
    }
    while (end > text && (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\r' || end[-1] == '\n')) {
        end--;
    }
    snprintf(out, size, "%.*s", (int)(end - text), text);
}

// Reads the options after a breakpoint's place: `after N` (from the Nth
// time on), `every N`, `if WATCH` (only where it is true) and `log TEXT`
// (said instead of stopping, `{WATCH}` worked out in it), in that order.
static bool readOptions(NoxVM *vm, Breakpoint *breakpoint, const char *options) {
    for (;;) {
        while (*options == ' ' || *options == '\t') {
            options++;
        }
        if (strncmp(options, "after ", 6) == 0 || strncmp(options, "every ", 6) == 0) {
            int *count = options[0] == 'a' ? &breakpoint->after : &breakpoint->every;
            char *end;
            *count = (int)strtol(options + 6, &end, 10);
            if (end == options + 6 || *count < 1) {
                say(vm, "'after' and 'every' take a count: break 12 after 10.\n");
                return false;
            }
            options = end;
        } else if (strncmp(options, "if ", 3) == 0) {
            const char *log = strstr(options, " log ");
            copyTrimmed(breakpoint->condition, sizeof(breakpoint->condition), options + 3, log);
            options = log != NULL ? log : options + strlen(options);
        } else if (strncmp(options, "log ", 4) == 0) {
            copyTrimmed(breakpoint->log, sizeof(breakpoint->log), options + 4, NULL);
            return true;
        } else if (*options == '\0' || *options == '\r' || *options == '\n') {
            return true;
        } else {
            say(vm, "After the line come 'after N', 'every N', 'if WATCH' or 'log TEXT'.\n");
            return false;
        }
    }
}

// break [MODULE:]LINE [OPTIONS]: a breakpoint, in the module of the frame
// looked at when none is named (see readOptions); with nothing, the list
// of them.
static bool commandBreak(NoxVM *vm, Debugger *debugger, const char *argument) {
    if (*argument == '\0') {
        listBreakpoints(vm, debugger);
        return false;
    }
    Breakpoint breakpoint;
    memset(&breakpoint, 0, sizeof(breakpoint));
    const char *place = argument;
    const char *placeEnd = place + strcspn(place, " \t");
    const char *colon = NULL;
    for (const char *c = place; c < placeEnd; c++) {
        colon = *c == ':' ? c : colon;
    }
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
    } else if (readOptions(vm, &breakpoint, placeEnd)) {
        debugger->breakpoints[debugger->breakpointCount++] = breakpoint;
        sayBreakpoint(vm, debugger->breakpointCount, &breakpoint);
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
    {"print", "p", commandPrint, "print WATCH: a variable there or a global, hero.hp, items[1], #items < 3"},
    {"break", "b", commandBreak, "break [MODULE:]LINE [after N] [every N] [if WATCH] [log TEXT {WATCH}]: stop there; alone: list them"},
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
    char chars[256];
    CutText text = {chars, sizeof(chars), 0};
    describeFrame(&text, &frame);
    say(vm, "%s %s", why, chars);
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

// Says a logpoint's text, each `{WATCH}` in it worked out, as the script
// prints.
static void sayLog(NoxVM *vm, const char *text) {
    char out[512];
    size_t length = 0;
    while (*text != '\0' && length < sizeof(out) - 2) {  // Room for the newline and the zero.
        const char *close = *text == '{' ? strchr(text, '}') : NULL;
        if (close == NULL) {
            out[length++] = *text++;
            continue;
        }
        char watch[CONDITION_SIZE];
        char error[128];
        snprintf(watch, sizeof(watch), "%.*s", (int)(close - text - 1), text + 1);
        const char *shown = error;
        if (evaluate(vm, 0, watch, error, sizeof(error))) {
            shown = nox_stringify(vm, -1, NULL);
        }
        length += (size_t)snprintf(out + length, sizeof(out) - length, "%s", shown);
        length = length < sizeof(out) - 2 ? length : sizeof(out) - 2;
        if (shown != error) {
            nox_pop(vm, 2);
        }
        text = close + 1;
    }
    out[length++] = '\n';
    out[length] = '\0';
    nox_print(vm, out);
}

// Whether the script stops at the breakpoint it came to: its count, its
// condition (a condition that cannot be worked out stops it, saying why);
// a logpoint says its text and lets it go on.
static bool stopsAt(NoxVM *vm, Breakpoint *breakpoint) {
    breakpoint->hits++;
    if (breakpoint->hits < breakpoint->after ||
        (breakpoint->every > 1 && (breakpoint->hits - (breakpoint->after > 1 ? breakpoint->after : 1)) % breakpoint->every != 0)) {
        return false;
    }
    if (breakpoint->condition[0] != '\0') {
        char error[128];
        if (!evaluate(vm, 0, breakpoint->condition, error, sizeof(error))) {
            say(vm, "Condition %s: %s\n", breakpoint->condition, error);
            return true;
        }
        bool truth = nox_to_bool(vm, -1);
        nox_pop(vm, 1);
        if (!truth) {
            return false;
        }
    }
    if (breakpoint->log[0] != '\0') {
        sayLog(vm, breakpoint->log);
        return false;
    }
    return true;
}

// Whether the script stops at a breakpoint of [line] of [module].
static bool atBreakpoint(NoxVM *vm, Debugger *debugger, const char *module, int line) {
    bool stops = false;
    for (int i = 0; i < debugger->breakpointCount; i++) {
        Breakpoint *breakpoint = &debugger->breakpoints[i];
        if (breakpoint->line == line && strcmp(breakpoint->module, module) == 0 && stopsAt(vm, breakpoint)) {
            stops = true;
        }
    }
    return stops;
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
    if (debugger->breakpointCount > 0 && nox_get_frame(vm, 0, &frame) && atBreakpoint(vm, debugger, frame.module, line)) {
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
    size_t length = nox_where(vm, text, sizeof(text));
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

/* Error reports (nox_set_report). */

// A string that grows in raw memory.
typedef struct {
    char *text;
    size_t length;
    size_t capacity;
} ErrorReport;

static void reportAdd(VM *vm, ErrorReport *report, const char *text, size_t length) {
    if (report->length + length + 1 > report->capacity) {
        size_t capacity = report->capacity < 256 ? 256 : report->capacity;
        while (report->length + length + 1 > capacity) {
            capacity *= 2;
        }
        report->text = (char *)noxRawReallocate(vm, report->text, capacity);
        report->capacity = capacity;
    }
    memcpy(report->text + report->length, text, length);
    report->length += length;
    report->text[report->length] = '\0';
}

static void reportText(VM *vm, ErrorReport *report, const char *text) {
    reportAdd(vm, report, text, strlen(text));
}

// [text] as a JSON string, cut to [most] bytes (0: whole) without
// splitting a UTF-8 sequence.
static void reportQuoted(VM *vm, ErrorReport *report, const char *text, size_t length, size_t most) {
    bool cut = most > 0 && length > most;
    if (cut) {
        length = most;
        while (length > 0 && ((unsigned char)text[length] & 0xC0) == 0x80) {
            length--;
        }
    }
    reportAdd(vm, report, "\"", 1);
    for (size_t i = 0; i < length; i++) {
        unsigned char c = (unsigned char)text[i];
        char escaped[8];
        if (c == '"' || c == '\\') {
            escaped[0] = '\\';
            escaped[1] = (char)c;
            reportAdd(vm, report, escaped, 2);
        } else if (c < 0x20) {
            snprintf(escaped, sizeof(escaped), "\\u%04x", c);
            reportText(vm, report, escaped);
        } else {
            reportAdd(vm, report, (const char *)&c, 1);
        }
    }
    if (cut) {
        reportText(vm, report, "...");
    }
    reportAdd(vm, report, "\"", 1);
}

static void reportField(VM *vm, ErrorReport *report, const char *name) {
    if (nox_get_field(vm, -1, name) == NOX_TYPE_NIL) {
        reportText(vm, report, "null");
        nox_pop(vm, 1);
        return;
    }
    size_t length;
    const char *text = nox_stringify(vm, -1, &length);
    reportQuoted(vm, report, text, length, 0);
    nox_pop(vm, 2);
}

#define REPORT_VALUE_BYTES 200

void noxWriteReport(VM *vm) {
    ErrorReport report = {NULL, 0, 0};
    reportText(vm, &report, "{\"nox\": \"" NOX_VERSION_STRING "\", \"kind\": ");
    nox_get_error(vm);
    reportField(vm, &report, "kind");
    reportText(vm, &report, ", \"message\": ");
    reportField(vm, &report, "message");
    nox_pop(vm, 1);
    reportText(vm, &report, ", \"frames\": [");
    NoxFrame frame;
    for (int level = 0; nox_get_frame(vm, level, &frame); level++) {
        char line[32];
        reportText(vm, &report, level > 0 ? ", {\"function\": " : "{\"function\": ");
        reportQuoted(vm, &report, frame.function, strlen(frame.function), 0);
        reportText(vm, &report, ", \"module\": ");
        reportQuoted(vm, &report, frame.module, strlen(frame.module), 0);
        snprintf(line, sizeof(line), ", \"line\": %d, \"locals\": {", frame.line);
        reportText(vm, &report, line);
        const char *name;
        for (int index = 0; (name = nox_get_local(vm, level, index)) != NULL; index++) {
            size_t length;
            const char *value = nox_stringify(vm, -1, &length);
            if (index > 0) {
                reportText(vm, &report, ", ");
            }
            reportQuoted(vm, &report, name, strlen(name), 0);
            reportText(vm, &report, ": ");
            reportQuoted(vm, &report, value, length, REPORT_VALUE_BYTES);
            nox_pop(vm, 2);
        }
        reportText(vm, &report, "}}");
    }
    reportText(vm, &report, "]}");
    noxFreeReport(vm);
    vm->report = report.text;
}

void noxFreeReport(VM *vm) {
    noxRawReallocate(vm, vm->report, 0);
    vm->report = NULL;
}

void nox_set_report(NoxVM *vm, bool on) {
    vm->reporting = on;
    if (!on) {
        noxFreeReport(vm);
    }
}

const char *nox_error_report(NoxVM *vm) {
    return vm->report;
}
