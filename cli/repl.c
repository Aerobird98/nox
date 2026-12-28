/* See repl.h. */

#include "repl.h"

#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "line.h"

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
    bool quiet;
    bool trying;      // The input is still to be read another way.
    bool incomplete;  // The first syntax error was at the end of the input.
    char *messages;   // All of them; NULL: none.
} replErrors;

static bool endsWith(const char *text, const char *suffix) {
    size_t length = strlen(text);
    size_t suffixLength = strlen(suffix);
    return length >= suffixLength && strcmp(text + length - suffixLength, suffix) == 0;
}

void replError(NoxVM *vm, NoxErrorType type, const char *chunk, int line, const char *message) {
    if (type != NOX_ERROR_SYNTAX || !replErrors.quiet) {
        NoxConfig plain;  // Told as every program tells it.
        nox_init_config(&plain);
        fflush(stdout);
        setColor(stderr, LINE_STYLE_ERROR);
        plain.error(vm, type, chunk, line, message);
        setColor(stderr, LINE_STYLE_PLAIN);
    } else if (!replErrors.trying) {
        // Input that stops in the middle of something fails where it ends,
        // or inside a string or comment that is still open.
        if (replErrors.messages == NULL) {
            replErrors.incomplete = endsWith(message, " near end.") || strcmp(message, "Unterminated string.") == 0 ||
                                    strcmp(message, "Unterminated block comment.") == 0;
        }
        appendText(&replErrors.messages, "line %d: %s\n", line, message);
    }
}

// Compiles [input] and pushes the function, keeping its syntax errors. The
// value of an expression without its semicolon is to be shown: [echo].
static bool loadInput(NoxVM *vm, const char *input, bool *echo) {
    free(replErrors.messages);
    replErrors.messages = NULL;
    replErrors.incomplete = false;
    replErrors.quiet = true;
    bool loaded = loadTyped(vm, "repl", input, echo, &replErrors.trying);
    replErrors.quiet = false;
    return loaded;
}

static void reportSyntaxErrors(void) {
    fflush(stdout);
    setColor(stderr, LINE_STYLE_ERROR);
    fputs(replErrors.messages, stderr);
    setColor(stderr, LINE_STYLE_PLAIN);
}

// Adds a line of any length from standard input to the text *[input]
// (NULL: none yet). False at the end of the input.
static bool readLine(char **input) {
    char piece[1024];
    bool readAny = false;
    while (fgets(piece, sizeof(piece), stdin) != NULL) {
        appendText(input, "%s", piece);
        if (strchr(piece, '\n') != NULL) {
            return true;
        }
        readAny = true;
    }
    return readAny;
}

static bool isBlank(const char *text) {
    return text[strspn(text, " \t\r\n")] == '\0';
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

// The style of each byte of [text], to free.
static unsigned char *stylesOf(const char *text, size_t length) {
    unsigned char *styles = (unsigned char *)reallocate(NULL, length + 1);
    memset(styles, LINE_STYLE_PLAIN, length + 1);
    replHighlight(text, length, styles, NULL);
    return styles;
}

// Prints [text] colored as the source it reads like, which the string form
// of a value mostly is.
static void printHighlighted(const char *text, size_t length) {
    unsigned char *styles = stylesOf(text, length);
    int style = LINE_STYLE_PLAIN;
    for (size_t i = 0; i < length; i++) {
        if (styles[i] != style) {
            style = styles[i];
            setColor(stdout, (LineStyle)style);
        }
        fputc(text[i], stdout);
    }
    if (style != LINE_STYLE_PLAIN) {
        setColor(stdout, LINE_STYLE_PLAIN);
    }
    fputc('\n', stdout);
    free(styles);
}

/* Completion */

// The names completion offers besides the keywords: those of the library,
// and every name that has been typed. Only the ones that are globals at the
// time are offered.
static LIST(char *) replNames;

static const char *const moduleNames[] = {"math", "string", "list", "map", "gc", "time", "utf8",
                                          "json", "serial", "debug", "io", "os", NULL};
static const char *const baseNames[] = {"print", "read", "error", "range", "type", "str", "num", "assert", "fiber", "clone", "same", NULL};

static void rememberName(const char *name, size_t length) {
    for (int i = 0; i < replNames.count; i++) {
        if (strncmp(replNames.values[i], name, length) == 0 && replNames.values[i][length] == '\0') {
            return;
        }
    }
    *ADD(char *, replNames) = copyText(name, length);
}

// Remembers the names in a piece of input that was run.
static void rememberNames(const char *text) {
    size_t length = strlen(text);
    unsigned char *styles = stylesOf(text, length);

    for (size_t i = 0; i < length;) {
        if (styles[i] != LINE_STYLE_PLAIN || !isNameStart(text[i])) {
            i++;
            continue;
        }
        size_t size = (size_t)nameLength(text + i);
        rememberName(text + i, size);
        i += size;
    }
    free(styles);
}

static bool hasPrefix(const char *word, const char *prefix, size_t length) {
    return strlen(word) >= length && memcmp(word, prefix, length) == 0;
}

// Adds the words of a NULL-ended list that start with [prefix].
static void completeFrom(const char *const *words, const char *prefix, size_t length, LineCompletions *completions) {
    for (; *words != NULL; words++) {
        if (hasPrefix(*words, prefix, length)) {
            lineAddCompletion(completions, *words);
        }
    }
}

// Adds the keys of the map on top of the stack, and of its class if it is an
// object, that start with [prefix].
static void completeMembers(NoxVM *vm, const char *prefix, size_t length, LineCompletions *completions) {
    while (nox_is_map(vm, -1)) {
        nox_push_nil(vm);
        while (nox_next(vm, -2)) {
            const char *key = nox_to_string(vm, -2, NULL);
            if (key != NULL && isNameStart(key[0]) && hasPrefix(key, prefix, length)) {
                lineAddCompletion(completions, key);
            }
            nox_pop(vm, 1);  // The value; the key stays for nox_next.
        }
        nox_get_class(vm, -1);  // Nil for all but an object.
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

    // Back over the names in front, joined by dots and arrows.
    size_t start = word;
    while (start > 0 && (text[start - 1] == '.' || (start > 1 && text[start - 2] == '-' && text[start - 1] == '>'))) {
        size_t end = start - (text[start - 1] == '.' ? 1 : 2);
        for (start = end; start > 0 && isNameChar(text[start - 1]);) {
            start--;
        }
        if (start == end) {
            return;  // Not a plain path: `f().x`, `a[1].x`.
        }
    }
    if (start < word) {
        int top = nox_get_top(vm);
        for (size_t i = start; i < word;) {
            size_t end = i + (size_t)nameLength(text + i);
            char *name = copyText(text + i, end - i);
            if (i == start) {
                nox_get_global(vm, name);
            } else {
                nox_get_field(vm, -1, name);
            }
            free(name);
            i = end + (text[end] == '.' ? 1 : 2);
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
        completeFrom(moduleNames, prefix, length, completions);
        return;
    }

    if (length == 0) {
        return;  // Everything there is would be no help.
    }
    completeFrom(keywords, prefix, length, completions);
    for (int i = 0; i < replNames.count; i++) {
        const char *name = replNames.values[i];
        if (hasPrefix(name, prefix, length)) {
            bool defined = nox_get_global(vm, name) != NOX_TYPE_NIL;
            nox_pop(vm, 1);
            if (defined) {
                lineAddCompletion(completions, name);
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
    if (nox_call(vm, 0) == NOX_OK) {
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
    fflush(stdout);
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
    if (home != NULL && home[0] != '\0') {
        char *path = formatText("%s/.nox_history", home);
        lineHistoryLoad(path);
        free(path);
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
    char *input;
    while ((input = lineRead(&config)) != NULL) {
        lineHistoryAdd(input);
        bool echo;
        if (isBlank(input)) {
            // Nothing to run.
        } else if (loadInput(vm, input, &echo)) {
            signal(SIGINT, onInterrupt);
            runLoaded(vm, echo);
            signal(SIGINT, SIG_DFL);
            rememberNames(input);
        } else {
            reportSyntaxErrors();
        }
        free(input);
    }
    interruptVM = NULL;
    for (int i = 0; i < replNames.count; i++) {
        free(replNames.values[i]);
    }
    free(replNames.values);
}

// Without a terminal: input that is piped in, or a console too old for the
// editor. Input that is not finished yet, such as an open block, continues
// on the next line; an empty line gives up on it and shows the error.
static void plainRepl(NoxVM *vm) {
    char *input = NULL;  // What there is of it, NULL before its first line.
    for (;;) {
        printf(input == NULL ? "×> " : ".. ");
        fflush(stdout);
        size_t lineStart = input != NULL ? strlen(input) : 0;
        if (!readLine(&input)) {
            printf("\n");
            break;
        }
        bool emptyLine = isBlank(input + lineStart);
        bool echo;
        if (emptyLine && lineStart == 0) {
            // Nothing to run.
        } else if (loadInput(vm, input, &echo)) {
            runLoaded(vm, echo);
        } else if (replErrors.incomplete && !emptyLine) {
            continue;  // Read more of it.
        } else {
            reportSyntaxErrors();
        }
        free(input);
        input = NULL;
    }
    free(input);
}

// The last semicolon of an input may be left out: the value of an
// expression without it is printed. An error in one input does not end the
// REPL.
void repl(NoxVM *vm) {
    if (lineInteractive()) {
        interactiveRepl(vm);
    } else {
        plainRepl(vm);
    }
    free(replErrors.messages);
}
