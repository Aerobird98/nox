/* The nox command line interpreter: runs a script file or starts a REPL. */

#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
    #include <io.h>
    #define writeError(text, length) _write(2, text, (unsigned)(length))
#else
    #include <unistd.h>
    #define writeError(text, length) write(2, text, length)
#endif

#include "dap.h"
#include "host.h"
#include "line.h"
#include "reducer.h"
#include "lsp.h"
#include "nox.h"
#include "test.h"

static char *readFile(const char *path) {
    char *source = tryReadFile(path);
    if (source == NULL) {
        fprintf(stderr, "Could not open file '%s'.\n", path);
        exit(74);  // EX_IOERR
    }
    return source;
}

// What is done with a script file: the options that take one.
typedef enum { FILE_RUN, FILE_CHECK, FILE_PROFILE, FILE_COVERAGE, FILE_DEBUG, FILE_FORMAT, FILE_TEST, FILE_REPORT, FILE_REDUCE } FileMode;

static FileMode fileMode(const char *option) {
    static const struct {
        const char *shortName;
        const char *longName;
        FileMode mode;
    } options[] = {{"-c", "--check", FILE_CHECK}, {"-p", "--profile", FILE_PROFILE}, {"-d", "--debug", FILE_DEBUG}, {"-C", "--coverage", FILE_COVERAGE},
                   {"-f", "--format", FILE_FORMAT}, {"-t", "--test", FILE_TEST}, {"-r", "--report", FILE_REPORT}, {"-R", "--reduce", FILE_REDUCE}};
    for (size_t i = 0; i < sizeof(options) / sizeof(options[0]); i++) {
        if (strcmp(option, options[i].shortName) == 0 || strcmp(option, options[i].longName) == 0) {
            return options[i].mode;
        }
    }
    return FILE_RUN;
}

// The debugger's commands, typed after a prompt.
static bool readDebugCommand(NoxVM *vm, char *line, size_t size, void *data) {
    (void)vm, (void)data;
    fputs("(debug) ", stdout);
    fflush(stdout);
    return fgets(line, (int)size, stdin) != NULL;
}

// A crash of the program (in C: a bug of Nox's or of a library) says
// which line of the scripts it came from before it ends the program as
// the crash would have.
static NoxVM *crashVM = NULL;

static void onCrash(int signal_) {
    static char where[4096];
    static const char head[] = "nox: crashed while running:\n";
    size_t length = nox_where(crashVM, where, sizeof(where));
    (void)!writeError(head, sizeof(head) - 1);
    (void)!writeError(where, length);
    signal(signal_, SIG_DFL);
    raise(signal_);
}

static void catchCrashes(NoxVM *vm) {
    static const int signals[] = {SIGSEGV, SIGFPE, SIGILL, SIGABRT,
#ifdef SIGBUS
                                  SIGBUS
#endif
    };
    crashVM = vm;
    for (size_t i = 0; i < sizeof(signals) / sizeof(signals[0]); i++) {
        signal(signals[i], onCrash);
    }
}

// Runs the script in the file [path] (profiled or in the debugger), or only
// checks it and the modules it imports (nox_check), which ends with 65 if
// anything was found.
// The main script of the program being measured, for coverageFile.
typedef struct {
    const char *name;
    const char *path;
    char file[NOX_PATH_MAX];
} MainScript;

static const char *coverageFile(NoxVM *vm, const char *module, void *data) {
    (void)vm;
    MainScript *main = (MainScript *)data;
    return programFile(module, main->name, main->path, main->file, sizeof(main->file)) ? main->file : NULL;
}

// Writes [text] into [name] in the current folder; false (and said) if it
// could not.
static bool writeText(const char *name, const char *text, size_t length) {
    FILE *file = fopen(name, "wb");
    bool written = file != NULL && fwrite(text, 1, length, file) == length;
    if (file != NULL) {
        fclose(file);
    }
    if (!written) {
        fprintf(stderr, "Could not write %s.\n", name);
    }
    return written;
}

// Writes the string on top of the stack into [name], as writeText.
static bool writeTop(NoxVM *vm, const char *name) {
    size_t length;
    const char *text = nox_to_string(vm, -1, &length);
    return writeText(name, text, length);
}

// Writes the time of each line of the run into nox-profile.json, for an
// editor to show beside the lines.
static void writeLineTimes(NoxVM *vm, const char *name, const char *path) {
    MainScript main = {name, path, ""};
    if (nox_profile_lines(vm, coverageFile, &main)) {
        writeTop(vm, "nox-profile.json");
        nox_pop(vm, 1);
    }
}

// Writes the coverage of the run into lcov.info, and how much of each file
// ran onto standard error, from the LH and LF lines of each file.
static void writeCoverage(NoxVM *vm, const char *name, const char *path) {
    MainScript main = {name, path, ""};
    if (!nox_profile_coverage(vm, coverageFile, &main)) {
        return;
    }
    const char *lcov = nox_to_string(vm, -1, NULL);
    if (writeTop(vm, "lcov.info")) {
        fprintf(stderr, "\nCoverage, written to lcov.info:\n");
    }
    const char *sourceFile = "";
    int sourceLength = 0, hit = 0;
    for (const char *line = lcov; *line != '\0';) {
        int lineLength = (int)strcspn(line, "\n");
        if (strncmp(line, "SF:", 3) == 0) {
            sourceFile = line + 3;
            sourceLength = lineLength - 3;
        } else if (strncmp(line, "LH:", 3) == 0) {
            hit = atoi(line + 3);
        } else if (strncmp(line, "LF:", 3) == 0) {
            int found = atoi(line + 3);
            fprintf(stderr, "%6.1f%% %5d of %5d lines  %.*s\n", found > 0 ? 100.0 * hit / found : 100.0, hit, found,
                    sourceLength, sourceFile);
        }
        line += lineLength + (line[lineLength] == '\n');
    }
    nox_pop(vm, 1);
}

// Formats each file of [paths] in place (nox_format), writing only those
// that change; ends with 65 if one cannot be read as tokens.
static int formatFiles(NoxVM *vm, const char *const *paths, int count) {
    int status = 0;
    for (int i = 0; i < count; i++) {
        char *source = readFile(paths[i]);
        size_t length;
        bool formatted = nox_format(vm, source);
        const char *text = nox_to_string(vm, -1, &length);
        if (!formatted) {
            fprintf(stderr, "%s: %s\n", paths[i], text);
            status = 65;
        } else if (strlen(source) != length || memcmp(source, text, length) != 0) {
            FILE *file = fopen(paths[i], "wb");
            if (file == NULL || fwrite(text, 1, length, file) != length) {
                fprintf(stderr, "Could not write %s.\n", paths[i]);
                status = 74;  // EX_IOERR
            }
            if (file != NULL) {
                fclose(file);
            }
        }
        nox_pop(vm, 1);
        free(source);
    }
    return status;
}

static int runFile(NoxVM *vm, const char *path, FileMode mode) {
    char *source = readFile(path);
    char name[256];
    scriptName(path, name, sizeof(name));
    int code;
    if (mode == FILE_CHECK) {
        code = nox_check(vm, name, source) ? 0 : 65;
    } else {
        if (mode == FILE_PROFILE || mode == FILE_COVERAGE) {
            nox_profile_start(vm);
        } else if (mode == FILE_DEBUG) {
            NoxDebugIO io = {readDebugCommand, NULL, NULL, NULL};
            nox_debug_attach(vm, &io);
        } else if (mode == FILE_REPORT) {
            nox_set_report(vm, true);
        }
        code = runSource(vm, name, source);
        fflush(stdout);  // The script's output before what is said of it.
        if (mode == FILE_COVERAGE) {
            writeCoverage(vm, name, path);
            nox_profile_stop(vm, 0);
            nox_pop(vm, 1);
        } else if (mode == FILE_PROFILE) {
            writeLineTimes(vm, name, path);
            if (nox_profile_stop(vm, 0)) {
                size_t length;
                const char *report = nox_to_string(vm, -1, &length);
                fputc('\n', stderr);
                fwrite(report, 1, length, stderr);
                nox_pop(vm, 1);
            }
        } else if (mode == FILE_REPORT && nox_error_report(vm) != NULL) {
            const char *report = nox_error_report(vm);
            if (writeText("nox-report.json", report, strlen(report))) {
                fprintf(stderr, "The error and the variables it saw are written to nox-report.json.\n");
            }
        }
    }
    free(source);
    return code;
}

/* The REPL */

// Whether the REPL colors its input and output when it runs on a terminal.
// The NO_COLOR environment variable turns the colors off as well.
#ifndef NOX_REPL_COLORS
    #define NOX_REPL_COLORS 1
#endif

static bool replColors = false;

static void setColor(FILE *stream, LineStyle style) {
    if (replColors) {
        fputs(lineStyleCode(style), stream);
    }
}

// While the REPL is only trying out whether its input compiles, syntax
// errors are kept here instead of being reported.
static struct {
    NoxErrorFn report;  // The default error callback.
    bool quiet;
    bool incomplete;  // The first syntax error was at the end of the input.
    int count;
    char messages[2048];
    size_t length;
} replErrors;

static bool endsWith(const char *text, const char *suffix) {
    size_t length = strlen(text);
    size_t suffixLength = strlen(suffix);
    return length >= suffixLength && strcmp(text + length - suffixLength, suffix) == 0;
}

static void replError(NoxVM *vm, NoxErrorType type, const char *chunk, int line, const char *message) {
    if (type != NOX_ERROR_SYNTAX || !replErrors.quiet) {
        fflush(stdout);
        setColor(stderr, LINE_STYLE_ERROR);
        replErrors.report(vm, type, chunk, line, message);
        setColor(stderr, LINE_STYLE_PLAIN);
        return;
    }

    // Input that stops in the middle of something fails where it ends, or
    // inside a string or comment that is still open.
    if (replErrors.count++ == 0) {
        replErrors.incomplete = endsWith(message, " near end.") || strcmp(message, "Unterminated string.") == 0 ||
                                strcmp(message, "Unterminated block comment.") == 0;
    }

    if (replErrors.length < sizeof(replErrors.messages)) {
        int written = snprintf(replErrors.messages + replErrors.length, sizeof(replErrors.messages) - replErrors.length,
                               "line %d: %s\n", line, message);
        if (written > 0) {
            replErrors.length += (size_t)written;
        }
    }
}

// Compiles [source] and pushes the function, keeping syntax errors quiet.
static bool tryLoad(NoxVM *vm, const char *source) {
    replErrors.quiet = true;
    replErrors.incomplete = false;
    replErrors.count = 0;
    replErrors.length = 0;
    replErrors.messages[0] = '\0';

    NoxResult result = nox_load(vm, "repl", source);

    replErrors.quiet = false;
    return result == NOX_OK;
}

// Compiles [input] and pushes the function. An expression typed without
// its semicolon compiles as the operand of a return, and sets [echo]: its
// value is to be shown.
static bool loadInput(NoxVM *vm, const char *input, bool *echo) {
    size_t size = strlen(input) + 16;
    char *wrapped = (char *)malloc(size);
    if (wrapped == NULL) {
        fprintf(stderr, "Not enough memory to read the input.\n");
        exit(74);  // EX_IOERR
    }
    snprintf(wrapped, size, "return %s\n;", input);
    *echo = tryLoad(vm, wrapped);
    free(wrapped);

    return *echo || tryLoad(vm, input);
}

static void reportSyntaxErrors(void) {
    fflush(stdout);
    setColor(stderr, LINE_STYLE_ERROR);
    fputs(replErrors.messages, stderr);
    setColor(stderr, LINE_STYLE_PLAIN);
}

// Appends a line of any length from stdin to [buffer], growing it as needed.
// Returns false at the end of the input.
static bool readLine(char **buffer, size_t *length, size_t *capacity) {
    bool readAny = false;

    for (;;) {
        if (*capacity - *length < 256) {
            *capacity = *capacity == 0 ? 1024 : *capacity * 2;
            *buffer = (char *)realloc(*buffer, *capacity);
            if (*buffer == NULL) {
                fprintf(stderr, "Not enough memory to read the input.\n");
                exit(74);  // EX_IOERR
            }
        }

        if (!fgets(*buffer + *length, (int)(*capacity - *length), stdin)) {
            (*buffer)[*length] = '\0';
            return readAny;
        }

        readAny = true;
        *length += strlen(*buffer + *length);

        if (*length > 0 && (*buffer)[*length - 1] == '\n') {
            return true;
        }
    }
}

static bool isBlank(const char *text) {
    for (; *text != '\0'; text++) {
        if (*text != ' ' && *text != '\t' && *text != '\r' && *text != '\n') {
            return false;
        }
    }
    return true;
}

/* Coloring Nox source */

static const char *const keywords[] = {"and", "break", "class", "continue", "def", "defer", "else", "false", "for",
                                       "fun", "if", "import", "in", "is", "match", "nil", "not",
                                       "or", "return", "true", "try", "var", "yield", NULL};

static bool isNameStart(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

static bool isDigit(char c) {
    return c >= '0' && c <= '9';
}

static bool isNameChar(char c) {
    return isNameStart(c) || isDigit(c);
}

static bool isKeyword(const char *name, size_t length) {
    for (int i = 0; keywords[i] != NULL; i++) {
        if (strlen(keywords[i]) == length && memcmp(keywords[i], name, length) == 0) {
            return true;
        }
    }
    return false;
}

static void paint(unsigned char *styles, size_t start, size_t end, LineStyle style) {
    memset(styles + start, style, end - start);
}

static size_t highlightCode(const char *text, size_t i, size_t length, unsigned char *styles, bool interpolation);

// Colors the string whose opening quote is at [i] and returns where it
// ends. The expressions interpolated into it are colored as code.
static size_t highlightString(const char *text, size_t i, size_t length, unsigned char *styles) {
    size_t start = i++;
    while (i < length && text[i] != '"') {
        if (text[i] == '\\' && i + 1 < length) {
            i += 2;
        } else if (text[i] == '%' && i + 1 < length && text[i + 1] == '(') {
            paint(styles, start, i + 2, LINE_STYLE_STRING);
            i = highlightCode(text, i + 2, length, styles, true);
            start = i > 0 && i <= length && text[i - 1] == ')' ? i - 1 : i;
        } else {
            i++;
        }
    }
    if (i < length) {
        i++;  // The closing quote.
    }
    paint(styles, start, i, LINE_STYLE_STRING);
    return i;
}

// Colors code from [i] on: to the end of the text, or inside a string to
// just past the parenthesis that closes the interpolation.
static size_t highlightCode(const char *text, size_t i, size_t length, unsigned char *styles, bool interpolation) {
    int parens = 0;

    while (i < length) {
        char c = text[i];
        char next = i + 1 < length ? text[i + 1] : '\0';

        if (c == '/' && next == '/') {
            size_t start = i;
            while (i < length && text[i] != '\n') {
                i++;
            }
            paint(styles, start, i, LINE_STYLE_COMMENT);
        } else if (c == '/' && next == '*') {
            // Block comments nest.
            size_t start = i;
            int depth = 1;
            i += 2;
            while (i < length && depth > 0) {
                if (text[i] == '/' && i + 1 < length && text[i + 1] == '*') {
                    depth++;
                    i += 2;
                } else if (text[i] == '*' && i + 1 < length && text[i + 1] == '/') {
                    depth--;
                    i += 2;
                } else {
                    i++;
                }
            }
            paint(styles, start, i, LINE_STYLE_COMMENT);
        } else if (c == '"') {
            i = highlightString(text, i, length, styles);
        } else if (isDigit(c)) {
            size_t start = i;
            while (i < length && (isNameChar(text[i]) || (text[i] == '.' && i + 1 < length && isDigit(text[i + 1])))) {
                i++;
            }
            paint(styles, start, i, LINE_STYLE_NUMBER);
        } else if (isNameStart(c)) {
            size_t start = i;
            while (i < length && isNameChar(text[i])) {
                i++;
            }
            // A keyword after a dot is the name of a field.
            bool field = start > 0 && text[start - 1] == '.';
            if (!field && isKeyword(text + start, i - start)) {
                bool literal = c == 't' || (c == 'n' && next == 'i') || (c == 'f' && next == 'a');
                paint(styles, start, i, literal ? LINE_STYLE_NUMBER : LINE_STYLE_KEYWORD);
            }
        } else {
            if (c == '(') {
                parens++;
            } else if (c == ')' && interpolation && parens-- == 0) {
                return i + 1;
            }
            i++;
        }
    }
    return i;
}

static void replHighlight(const char *text, size_t length, unsigned char *styles, void *data) {
    highlightCode(text, 0, length, styles, false);
}

// Prints [text] colored as the source it reads like, which the string form
// of a value mostly is.
static void printHighlighted(const char *text, size_t length) {
    unsigned char *styles = replColors && length > 0 ? (unsigned char *)calloc(length, 1) : NULL;
    if (styles == NULL) {
        printf("%.*s\n", (int)length, text);
        return;
    }

    replHighlight(text, length, styles, NULL);
    int style = LINE_STYLE_PLAIN;
    for (size_t i = 0; i < length; i++) {
        if (styles[i] != style) {
            style = styles[i];
            fputs(lineStyleCode((LineStyle)style), stdout);
        }
        fputc(text[i], stdout);
    }
    fputs(lineStyleCode(LINE_STYLE_PLAIN), stdout);
    fputc('\n', stdout);
    free(styles);
}

/* Completion */

// The names completion offers besides the keywords: those of the library,
// and every name that has been typed. Only the ones that are globals at the
// time are offered.
static struct {
    char **items;
    size_t count;
    size_t capacity;
} replNames;

static const char *const moduleNames[] = {"math", "string", "list", "map", "gc", "time", "utf8",
                                          "json", "serial", "debug", "io", "os", NULL};
static const char *const baseNames[] = {"print", "read", "error", "range", "type", "str", "num", "assert", "fiber", "clone", NULL};

static void rememberName(const char *name, size_t length) {
    if (length == 0 || length > 255 || replNames.count >= 4096) {
        return;
    }
    for (size_t i = 0; i < replNames.count; i++) {
        if (strlen(replNames.items[i]) == length && memcmp(replNames.items[i], name, length) == 0) {
            return;
        }
    }
    if (replNames.count == replNames.capacity) {
        size_t capacity = replNames.capacity * 2 + 64;
        char **items = (char **)realloc(replNames.items, capacity * sizeof(char *));
        if (items == NULL) {
            return;
        }
        replNames.items = items;
        replNames.capacity = capacity;
    }
    char *copy = (char *)malloc(length + 1);
    if (copy == NULL) {
        return;
    }
    memcpy(copy, name, length);
    copy[length] = '\0';
    replNames.items[replNames.count++] = copy;
}

// Remembers the names in a piece of input that was run.
static void rememberNames(const char *text) {
    size_t length = strlen(text);
    unsigned char *styles = (unsigned char *)calloc(length + 1, 1);
    if (styles == NULL) {
        return;
    }
    replHighlight(text, length, styles, NULL);

    for (size_t i = 0; i < length;) {
        if (styles[i] != LINE_STYLE_PLAIN || !isNameStart(text[i])) {
            i++;
            continue;
        }
        size_t start = i;
        while (i < length && isNameChar(text[i])) {
            i++;
        }
        rememberName(text + start, i - start);
    }
    free(styles);
}

static void freeNames(void) {
    for (size_t i = 0; i < replNames.count; i++) {
        free(replNames.items[i]);
    }
    free(replNames.items);
    replNames.items = NULL;
    replNames.count = 0;
    replNames.capacity = 0;
}

static bool hasPrefix(const char *word, const char *prefix, size_t length) {
    return strlen(word) >= length && memcmp(word, prefix, length) == 0;
}

// Adds the keys of the map on top of the stack, and of its parents, that
// start with [prefix].
static void completeMembers(NoxVM *vm, const char *prefix, size_t length, LineCompletions *completions) {
    for (int depth = 0; depth < 64 && nox_is_map(vm, -1); depth++) {
        nox_push_nil(vm);
        while (nox_next(vm, -2)) {
            const char *key = nox_to_string(vm, -2, NULL);
            if (key != NULL && isNameStart(key[0]) && hasPrefix(key, prefix, length)) {
                lineAddCompletion(completions, key);
            }
            nox_pop(vm, 1);  // The value; the key stays for nox_next.
        }
        nox_get_parent(vm, -1);
    }
}

// Completes a name, or after `.` and `->` a member of the value in front:
// `math.fl` becomes `math.floor`. Only globals and their fields are looked
// at, which runs no code.
static void replComplete(const char *text, size_t position, size_t *wordStart, LineCompletions *completions, void *data) {
    NoxVM *vm = (NoxVM *)data;

    size_t word = position;
    while (word > 0 && isNameChar(text[word - 1])) {
        word--;
    }
    *wordStart = word;
    const char *prefix = text + word;
    size_t length = position - word;

    // The names in front, joined by dots and arrows, innermost last.
    size_t path[8];
    size_t pathLengths[8];
    int depth = 0;
    size_t i = word;
    for (;;) {
        if (i >= 1 && text[i - 1] == '.') {
            i -= 1;
        } else if (i >= 2 && text[i - 1] == '>' && text[i - 2] == '-') {
            i -= 2;
        } else {
            break;
        }
        size_t end = i;
        while (i > 0 && isNameChar(text[i - 1])) {
            i--;
        }
        if (i == end || depth == 8) {
            return;  // Not a plain path: `f().x`, `a[1].x`.
        }
        path[depth] = i;
        pathLengths[depth] = end - i;
        depth++;
    }

    if (depth > 0) {
        int top = nox_get_top(vm);
        char name[256];
        for (int segment = depth - 1; segment >= 0; segment--) {
            if (pathLengths[segment] >= sizeof(name)) {
                nox_set_top(vm, top);
                return;
            }
            memcpy(name, text + path[segment], pathLengths[segment]);
            name[pathLengths[segment]] = '\0';
            if (segment == depth - 1) {
                nox_get_global(vm, name);
            } else {
                nox_get_field(vm, -1, name);
            }
        }
        completeMembers(vm, prefix, length, completions);
        nox_set_top(vm, top);
        return;
    }

    // After `import` only a module can follow.
    size_t before = word;
    while (before > 0 && text[before - 1] == ' ') {
        before--;
    }
    if (before >= 6 && before < word && memcmp(text + before - 6, "import", 6) == 0 &&
        (before == 6 || !isNameChar(text[before - 7]))) {
        for (int m = 0; moduleNames[m] != NULL; m++) {
            if (hasPrefix(moduleNames[m], prefix, length)) {
                lineAddCompletion(completions, moduleNames[m]);
            }
        }
        return;
    }

    if (length == 0) {
        return;  // Everything there is would be no help.
    }
    for (int k = 0; keywords[k] != NULL; k++) {
        if (hasPrefix(keywords[k], prefix, length)) {
            lineAddCompletion(completions, keywords[k]);
        }
    }
    for (size_t n = 0; n < replNames.count; n++) {
        if (hasPrefix(replNames.items[n], prefix, length)) {
            bool defined = nox_get_global(vm, replNames.items[n]) != NOX_TYPE_NIL;
            nox_pop(vm, 1);
            if (defined) {
                lineAddCompletion(completions, replNames.items[n]);
            }
        }
    }
}

/* Running the input */

// Ctrl+C while a script runs stops the script, not the REPL.
static NoxVM *interruptVM = NULL;

static void onInterrupt(int signal_) {
    // Some platforms take the handler off once it has run.
    signal(SIGINT, onInterrupt);
    if (interruptVM != NULL) {
        nox_interrupt(interruptVM);
    }
}

// Runs the function nox_load pushed. With [echo], prints what it returned
// unless that is nil.
static void runLoaded(NoxVM *vm, bool echo) {
    if (nox_call(vm, 0) != NOX_OK) {
        return;
    }

    if (echo && !nox_is_nil(vm, -1)) {
        // Strings are shown as print shows them inside a list: quoted.
        nox_new_list(vm);
        nox_push_value(vm, -2);
        nox_append(vm, -2);
        size_t length;
        const char *text = nox_stringify(vm, -1, &length);
        printHighlighted(text + 1, length - 2);
        nox_pop(vm, 2);
    }

    nox_pop(vm, 1);
}

// Whether the editor's input can be run as it is, or stops in the middle of
// something and continues on the next line.
static bool replIsComplete(const char *text, void *data) {
    NoxVM *vm = (NoxVM *)data;
    bool echo;
    if (loadInput(vm, text, &echo)) {
        nox_pop(vm, 1);
        return true;
    }
    return !replErrors.incomplete;
}

// The history is kept in the user's home directory.
static void loadHistory(void) {
    const char *home = getenv("HOME");
#ifdef _WIN32
    if (home == NULL || home[0] == '\0') {
        home = getenv("USERPROFILE");
    }
#endif
    if (home == NULL || home[0] == '\0') {
        return;
    }
    char path[4096];
    if (snprintf(path, sizeof(path), "%s/.nox_history", home) < (int)sizeof(path)) {
        lineHistoryLoad(path);
    }
}

// The REPL on a terminal, with the line editor: the input is edited as a
// whole, however many lines it has, and comes back from the history that
// way.
static void interactiveRepl(NoxVM *vm) {
    const char *noColor = getenv("NO_COLOR");
    replColors = NOX_REPL_COLORS && (noColor == NULL || noColor[0] == '\0');

    LineConfig config;
    config.prompt = "×> ";
    config.continuation = ".. ";
    config.colors = replColors;
    config.isComplete = replIsComplete;
    config.highlight = replHighlight;
    config.complete = replComplete;
    config.data = vm;

    loadHistory();
    for (int i = 0; baseNames[i] != NULL; i++) {
        rememberName(baseNames[i], strlen(baseNames[i]));
    }
    for (int i = 0; moduleNames[i] != NULL; i++) {
        rememberName(moduleNames[i], strlen(moduleNames[i]));
    }

    interruptVM = vm;

    for (;;) {
        char *input = lineRead(&config);
        if (input == NULL) {
            break;
        }
        if (isBlank(input)) {
            free(input);
            continue;
        }

        lineHistoryAdd(input);

        bool echo;
        if (loadInput(vm, input, &echo)) {
            signal(SIGINT, onInterrupt);
            runLoaded(vm, echo);
            signal(SIGINT, SIG_DFL);
            fflush(stdout);
            rememberNames(input);
        } else {
            reportSyntaxErrors();
        }
        free(input);
    }

    interruptVM = NULL;
    freeNames();
}

// Reads and runs input until it ends. Input that is not finished yet, such
// as an open block, continues on the next line; an empty line gives up on it
// and shows the error. An expression typed without its semicolon is
// evaluated and its value printed.
// An error in one input does not end the REPL, so it always exits with 0.
static void repl(NoxVM *vm) {
    if (lineInteractive()) {
        interactiveRepl(vm);
        return;
    }

    // Not a terminal: input that is piped in, or a console too old for the
    // editor.
    char *input = NULL;
    size_t length = 0;
    size_t capacity = 0;

    for (;;) {
        printf(length == 0 ? "×> " : ".. ");
        fflush(stdout);

        size_t lineStart = length;
        if (!readLine(&input, &length, &capacity)) {
            printf("\n");
            break;
        }

        bool emptyLine = isBlank(input + lineStart);
        if (emptyLine && lineStart == 0) {
            length = 0;
            continue;
        }

        bool echo;
        if (loadInput(vm, input, &echo)) {
            runLoaded(vm, echo);
        } else if (replErrors.incomplete && !emptyLine) {
            continue;  // Read more of it.
        } else {
            reportSyntaxErrors();
        }

        length = 0;
    }

    free(input);
}

static void printUsage(FILE *file, const char *program) {
    fprintf(file,
            "Usage: %s [option] [script [arguments]]\n"
            "\n"
            "  %s                       start the interactive prompt\n"
            "  %s script [arguments]    run a script file\n"
            "  %s -e code [arguments]   run the code given (also --eval)\n"
            "  %s -c script             look for mistakes in a script and the modules\n"
            "                            it imports, running nothing (also --check)\n"
            "  %s -p script [arguments] run a script and tell where its time went\n"
            "                            (also --profile)\n"
            "  %s -C script [arguments] run a script and write which lines ran into\n"
            "                            lcov.info (also --coverage)\n"
            "  %s -f script...          format the scripts in place: indent, spaces\n"
            "                            and comments the one way (also --format)\n"
            "  %s -t script...          run the tests of the scripts: each function\n"
            "                            named test...; script:name runs one (also --test)\n"
            "  %s -r script [arguments] run a script and, if it fails, write the\n"
            "                            error and the variables of each function\n"
            "                            running into nox-report.json (also --report)\n"
            "  %s -R script [arguments] if the script fails, write the smallest script\n"
            "                            that fails the same way beside it, as\n"
            "                            script.reduced.nox (also --reduce)\n"
            "  %s -d script [arguments] run a script in the debugger: it stops at the\n"
            "                            first line; help lists its commands (also --debug)\n"
            "  %s --lsp                 serve an editor: the language server protocol\n"
            "                            on standard input and output\n"
            "  %s --dap                 debug for an editor: the debug adapter protocol\n"
            "                            on standard input and output\n"
            "  %s -v                    print the version (also --version)\n"
            "  %s -h                    print this (also --help)\n"
            "\n"
            "A script finds its arguments in os.args. The command ends with the\n"
            "number the script returns from its top level, 0 without one, 65 for\n"
            "a syntax error or anything a check finds, and 70 for an error while\n"
            "running.\n",
            program, program, program, program, program, program, program, program, program, program, program, program,
            program, program, program, program);
}

int main(int argc, const char *argv[]) {
    const char *script = NULL;  // The file to run,
    const char *code = NULL;    // or the code itself;
    int rest = argc;            // its arguments start here.
    FileMode mode = FILE_RUN;   // What is done with the file.

    if (argc > 1) {
        const char *first = argv[1];
        if (strcmp(first, "-v") == 0 || strcmp(first, "--version") == 0) {
            printf("nox %s\n", NOX_VERSION_STRING);
            return 0;
        }
        if (strcmp(first, "--lsp") == 0) {
            return runLanguageServer();
        }
        if (strcmp(first, "--dap") == 0) {
            return runDebugAdapter(NULL);
        }
        if (strcmp(first, "-h") == 0 || strcmp(first, "--help") == 0) {
            printUsage(stdout, argv[0]);
            return 0;
        }
        if (strcmp(first, "-e") == 0 || strcmp(first, "--eval") == 0) {
            if (argc < 3) {
                fprintf(stderr, "%s: %s needs the code to run.\n", argv[0], first);
                return 64;  // EX_USAGE
            }
            code = argv[2];
            rest = 3;
        } else if ((mode = fileMode(first)) != FILE_RUN) {
            if (argc < 3) {
                fprintf(stderr, "%s: %s needs the script.\n", argv[0], first);
                return 64;  // EX_USAGE
            }
            if (mode == FILE_TEST) {
                return runTests(NULL, NULL, argv + 2, argc - 2);  // A VM for each file.
            }
            if (mode == FILE_REDUCE) {
                return reduceFile(argv[2], argv + 3, argc - 3);  // A VM for each try.
            }
            script = argv[2];
            rest = 3;
        } else if (strcmp(first, "--") == 0 && argc > 2) {
            script = argv[2];  // A script whose name starts with a dash.
            rest = 3;
        } else if (first[0] == '-' && first[1] != '\0') {
            fprintf(stderr, "%s: unknown option '%s'.\n", argv[0], first);
            printUsage(stderr, argv[0]);
            return 64;  // EX_USAGE
        } else {
            script = first;
            rest = 2;
        }
    }
    bool interactive = script == NULL && code == NULL;

    NoxConfig config;
    nox_init_config(&config);
    config.load = loadModule;
    if (interactive) {
        replErrors.report = config.error;
        config.error = replError;
    }

    NoxVM *vm = nox_new(&config);
    if (vm == NULL) {
        fprintf(stderr, "Not enough memory to create the VM.\n");
        return 70;  // EX_SOFTWARE
    }

    openLibraries(vm);
    setArguments(vm, argc - rest, argv + rest);
    catchCrashes(vm);

    int status = 0;
    if (interactive) {
        printf("%s %s Copyright (c) 2020-2026 Aerobird98\n", argv[0], NOX_VERSION_STRING);
        repl(vm);
    } else if (code != NULL) {
        status = runSource(vm, "eval", code);
    } else {
        setModuleDirectory(script);
        status = mode == FILE_FORMAT ? formatFiles(vm, argv + 2, argc - 2) : runFile(vm, script, mode);
    }

    nox_free(vm);
    return status;
}
