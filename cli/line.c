/* The line editor of the REPL; see line.h.

   The terminal is driven with the handful of ANSI escape sequences every
   terminal of the last decades understands, the Windows console (from
   Windows 10 on) included once it is asked to. So only the part that talks
   to the operating system differs per platform: switching the terminal to
   raw mode, reading a byte, asking whether more input waits and how wide
   the window is. */

#ifndef _WIN32
    // For termios, select and ioctl under -std=c99.
    #define _DEFAULT_SOURCE
    #define _DARWIN_C_SOURCE
#endif

#include "line.h"
#include "host.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// How many inputs the history keeps, and how many spaces Tab and a new
// line after an opening bracket indent by.
#ifndef NOX_REPL_HISTORY
    #define NOX_REPL_HISTORY 1000
#endif
#ifndef NOX_REPL_INDENT
    #define NOX_REPL_INDENT 4
#endif

#define HISTORY_MAX  NOX_REPL_HISTORY
#define INDENT_WIDTH NOX_REPL_INDENT

static void restoreTerminal(void);

static void *grow(void *block, size_t size) {
    block = realloc(block, size);
    if (block == NULL) {
        restoreTerminal();
        fprintf(stderr, "Not enough memory to read the input.\n");
        exit(74);  // EX_IOERR
    }
    return block;
}

static char *copyText(const char *text, size_t length) {
    char *copy = (char *)grow(NULL, length + 1);
    memcpy(copy, text, length);
    copy[length] = '\0';
    return copy;
}

/* The operating system */

#ifdef _WIN32

    #include <windows.h>

    #ifndef ENABLE_VIRTUAL_TERMINAL_PROCESSING
        #define ENABLE_VIRTUAL_TERMINAL_PROCESSING 0x0004
    #endif
    #ifndef ENABLE_VIRTUAL_TERMINAL_INPUT
        #define ENABLE_VIRTUAL_TERMINAL_INPUT 0x0200
    #endif

static HANDLE consoleInput;
static HANDLE consoleOutput;
static DWORD inputMode;
static DWORD outputMode;
static UINT outputCodePage;
static bool outputPrepared = false;
static bool rawMode = false;

// The bytes of the character read last that have not been handed out yet:
// the console gives UTF-16, the editor works in UTF-8.
static unsigned char pendingBytes[4];
static int pendingCount = 0;

static void restoreTerminal(void) {
    if (rawMode) {
        SetConsoleMode(consoleInput, inputMode);
        rawMode = false;
    }
}

static void restoreOutput(void) {
    restoreTerminal();
    if (outputPrepared) {
        SetConsoleMode(consoleOutput, outputMode);
        SetConsoleOutputCP(outputCodePage);
        outputPrepared = false;
    }
}

static bool prepareTerminal(void) {
    consoleInput = GetStdHandle(STD_INPUT_HANDLE);
    consoleOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    if (!GetConsoleMode(consoleInput, &inputMode) || !GetConsoleMode(consoleOutput, &outputMode)) {
        return false;  // Redirected.
    }

    // Consoles older than Windows 10 refuse these modes; the REPL then
    // reads its input the plain way.
    if (!SetConsoleMode(consoleInput, ENABLE_VIRTUAL_TERMINAL_INPUT)) {
        return false;
    }
    SetConsoleMode(consoleInput, inputMode);
    if (!SetConsoleMode(consoleOutput, outputMode | ENABLE_PROCESSED_OUTPUT | ENABLE_VIRTUAL_TERMINAL_PROCESSING)) {
        return false;
    }

    // A program started in a process group of its own, as some launchers
    // and CI runners start them, inherits a setting that ignores Ctrl+C.
    // The REPL needs Ctrl+C to stop a script that runs too long.
    SetConsoleCtrlHandler(NULL, FALSE);

    outputCodePage = GetConsoleOutputCP();
    SetConsoleOutputCP(CP_UTF8);
    outputPrepared = true;
    atexit(restoreOutput);
    return true;
}

static bool enterRawMode(void) {
    // No line input, no echo, and Ctrl+C arrives as a character.
    if (!SetConsoleMode(consoleInput, ENABLE_VIRTUAL_TERMINAL_INPUT)) {
        return false;
    }
    rawMode = true;
    return true;
}

static int readByte(void) {
    if (pendingCount == 0) {
        WCHAR unit;
        DWORD count;
        if (!ReadConsoleW(consoleInput, &unit, 1, &count, NULL) || count == 0) {
            return -1;
        }

        unsigned long code = unit;
        if (unit >= 0xD800 && unit <= 0xDBFF) {
            WCHAR low;
            if (!ReadConsoleW(consoleInput, &low, 1, &count, NULL) || count == 0) {
                return -1;
            }
            code = 0x10000 + (((unsigned long)unit - 0xD800) << 10) + ((unsigned long)low - 0xDC00);
        }

        // Stored last byte first, to be handed out from the end.
        if (code < 0x80) {
            pendingBytes[pendingCount++] = (unsigned char)code;
        } else if (code < 0x800) {
            pendingBytes[pendingCount++] = (unsigned char)(0x80 | (code & 0x3F));
            pendingBytes[pendingCount++] = (unsigned char)(0xC0 | (code >> 6));
        } else if (code < 0x10000) {
            pendingBytes[pendingCount++] = (unsigned char)(0x80 | (code & 0x3F));
            pendingBytes[pendingCount++] = (unsigned char)(0x80 | ((code >> 6) & 0x3F));
            pendingBytes[pendingCount++] = (unsigned char)(0xE0 | (code >> 12));
        } else {
            pendingBytes[pendingCount++] = (unsigned char)(0x80 | (code & 0x3F));
            pendingBytes[pendingCount++] = (unsigned char)(0x80 | ((code >> 6) & 0x3F));
            pendingBytes[pendingCount++] = (unsigned char)(0x80 | ((code >> 12) & 0x3F));
            pendingBytes[pendingCount++] = (unsigned char)(0xF0 | (code >> 18));
        }
    }
    return pendingBytes[--pendingCount];
}

// Whether a typed character waits in the console's queue, which also holds
// key releases and other events that are not input.
static bool characterQueued(void) {
    INPUT_RECORD records[64];
    DWORD count;
    if (!PeekConsoleInputW(consoleInput, records, 64, &count)) {
        return false;
    }
    for (DWORD i = 0; i < count; i++) {
        if (records[i].EventType == KEY_EVENT && records[i].Event.KeyEvent.bKeyDown &&
            records[i].Event.KeyEvent.uChar.UnicodeChar != 0) {
            return true;
        }
    }
    return false;
}

static bool inputPending(int milliseconds) {
    if (pendingCount > 0) {
        return true;
    }
    for (;;) {
        if (characterQueued()) {
            return true;
        }
        if (milliseconds <= 0) {
            return false;
        }
        Sleep(5);
        milliseconds -= 5;
    }
}

static int terminalWidth(void) {
    CONSOLE_SCREEN_BUFFER_INFO info;
    if (!GetConsoleScreenBufferInfo(consoleOutput, &info)) {
        return 80;
    }
    return info.srWindow.Right - info.srWindow.Left + 1;
}

static void writeTerminal(const char *bytes, size_t length) {
    fflush(stdout);
    DWORD written;
    WriteFile(consoleOutput, bytes, (DWORD)length, &written, NULL);
}

#else

    #include <errno.h>
    #include <sys/ioctl.h>
    #include <sys/select.h>
    #include <termios.h>
    #include <unistd.h>

static struct termios cookedMode;
static bool rawMode = false;

static void restoreTerminal(void) {
    if (rawMode) {
        tcsetattr(STDIN_FILENO, TCSADRAIN, &cookedMode);
        rawMode = false;
    }
}

static bool prepareTerminal(void) {
    if (!isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO)) {
        return false;
    }
    const char *term = getenv("TERM");
    if (term == NULL || strcmp(term, "dumb") == 0) {
        return false;
    }
    if (tcgetattr(STDIN_FILENO, &cookedMode) != 0) {
        return false;
    }
    atexit(restoreTerminal);
    return true;
}

static bool enterRawMode(void) {
    if (tcgetattr(STDIN_FILENO, &cookedMode) != 0) {
        return false;
    }

    // No line input, no echo, Ctrl+C arrives as a character and output is
    // written as it is.
    struct termios raw = cookedMode;
    raw.c_iflag &= ~(tcflag_t)(BRKINT | ICRNL | INPCK | ISTRIP | IXON);
    raw.c_oflag &= ~(tcflag_t)OPOST;
    raw.c_cflag |= CS8;
    raw.c_lflag &= ~(tcflag_t)(ECHO | ICANON | IEXTEN | ISIG);
    raw.c_cc[VMIN] = 1;
    raw.c_cc[VTIME] = 0;
    if (tcsetattr(STDIN_FILENO, TCSADRAIN, &raw) != 0) {
        return false;
    }
    rawMode = true;
    return true;
}

static int readByte(void) {
    for (;;) {
        unsigned char byte;
        ssize_t count = read(STDIN_FILENO, &byte, 1);
        if (count == 1) {
            return byte;
        }
        if (count == 0 || errno != EINTR) {
            return -1;
        }
    }
}

static bool inputPending(int milliseconds) {
    return inputWaiting(milliseconds);
}

static int terminalWidth(void) {
    struct winsize size;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &size) != 0 || size.ws_col == 0) {
        return 80;
    }
    return size.ws_col;
}

static void writeTerminal(const char *bytes, size_t length) {
    fflush(stdout);
    while (length > 0) {
        ssize_t count = write(STDOUT_FILENO, bytes, length);
        if (count < 0) {
            if (errno == EINTR) {
                continue;
            }
            return;
        }
        bytes += count;
        length -= (size_t)count;
    }
}

#endif

bool lineInteractive(void) {
    static int interactive = -1;
    if (interactive < 0) {
        interactive = prepareTerminal() ? 1 : 0;
    }
    return interactive == 1;
}

/* Keys */

enum {
    KEY_CTRL_A = 1,
    KEY_CTRL_B = 2,
    KEY_CTRL_C = 3,
    KEY_CTRL_D = 4,
    KEY_CTRL_E = 5,
    KEY_CTRL_F = 6,
    KEY_CTRL_H = 8,
    KEY_TAB = 9,
    KEY_LINE_FEED = 10,
    KEY_CTRL_K = 11,
    KEY_CTRL_L = 12,
    KEY_ENTER = 13,
    KEY_CTRL_N = 14,
    KEY_CTRL_P = 16,
    KEY_CTRL_U = 21,
    KEY_CTRL_W = 23,
    KEY_CTRL_Z = 26,
    KEY_ESCAPE = 27,
    KEY_BACKSPACE = 127,

    // Past the bytes: the keys that arrive as escape sequences.
    KEY_NONE = 256,
    KEY_END_OF_INPUT,
    KEY_UP,
    KEY_DOWN,
    KEY_LEFT,
    KEY_RIGHT,
    KEY_WORD_LEFT,
    KEY_WORD_RIGHT,
    KEY_HOME,
    KEY_END,
    KEY_DELETE,
    KEY_DELETE_WORD,
};

// The key of the sequence ESC [ parameters final.
static int csiKey(const char *parameters, int final) {
    // A second parameter is the modifier: 3 is Alt, 5 is Ctrl.
    const char *semicolon = strchr(parameters, ';');
    bool modified = semicolon != NULL && semicolon[1] != '1' && semicolon[1] != '\0';

    switch (final) {
        case 'A':
            return KEY_UP;
        case 'B':
            return KEY_DOWN;
        case 'C':
            return modified ? KEY_WORD_RIGHT : KEY_RIGHT;
        case 'D':
            return modified ? KEY_WORD_LEFT : KEY_LEFT;
        case 'H':
            return KEY_HOME;
        case 'F':
            return KEY_END;
        case '~':
            switch (atoi(parameters)) {
                case 1:
                case 7:
                    return KEY_HOME;
                case 4:
                case 8:
                    return KEY_END;
                case 3:
                    return modified ? KEY_DELETE_WORD : KEY_DELETE;
                default:
                    return KEY_NONE;
            }
        default:
            return KEY_NONE;
    }
}

static int readKey(void) {
    int byte = readByte();
    if (byte < 0) {
        return KEY_END_OF_INPUT;
    }
    if (byte != KEY_ESCAPE) {
        return byte;
    }

    // The Escape key itself, or the start of a sequence? The rest of a
    // sequence follows at once.
    if (!inputPending(50)) {
        return KEY_ESCAPE;
    }

    byte = readByte();
    switch (byte) {
        case '[': {
            char parameters[16];
            size_t length = 0;
            for (;;) {
                byte = readByte();
                if (byte < 0) {
                    return KEY_END_OF_INPUT;
                }
                if (byte >= 0x40 && byte <= 0x7E) {
                    break;
                }
                if (length < sizeof(parameters) - 1) {
                    parameters[length++] = (char)byte;
                }
            }
            parameters[length] = '\0';
            return csiKey(parameters, byte);
        }
        case 'O':
            return csiKey("", readByte());
        case 'b':
            return KEY_WORD_LEFT;
        case 'f':
            return KEY_WORD_RIGHT;
        case 'd':
            return KEY_DELETE_WORD;
        case KEY_BACKSPACE:
        case KEY_CTRL_H:
            return KEY_CTRL_W;
        default:
            return byte < 0 ? KEY_END_OF_INPUT : KEY_NONE;
    }
}

/* Output */

// What is written to the terminal is put together first and written in one
// piece, so a redraw does not flicker.
typedef struct {
    char *bytes;
    size_t length;
    size_t capacity;
} Output;

static void outputBytes(Output *output, const char *bytes, size_t length) {
    if (length == 0) {
        return;  // Nothing to copy, and maybe no buffer yet to copy it to.
    }
    if (output->length + length > output->capacity) {
        output->capacity = (output->length + length) * 2 + 256;
        output->bytes = (char *)grow(output->bytes, output->capacity);
    }
    memcpy(output->bytes + output->length, bytes, length);
    output->length += length;
}

static void outputText(Output *output, const char *text) {
    outputBytes(output, text, strlen(text));
}

static void outputFormat(Output *output, const char *format, ...) {
    char text[64];
    va_list arguments;
    va_start(arguments, format);
    vsnprintf(text, sizeof(text), format, arguments);
    va_end(arguments);
    outputText(output, text);
}

static void outputFlush(Output *output) {
    writeTerminal(output->bytes, output->length);
    free(output->bytes);
    output->bytes = NULL;
    output->length = 0;
    output->capacity = 0;
}

const char *lineStyleCode(LineStyle style) {
    switch (style) {
        case LINE_STYLE_KEYWORD:
            return "\x1b[0;35m";  // Magenta.
        case LINE_STYLE_STRING:
            return "\x1b[0;32m";  // Green.
        case LINE_STYLE_NUMBER:
            return "\x1b[0;33m";  // Yellow.
        case LINE_STYLE_COMMENT:
            return "\x1b[0;90m";  // Gray.
        case LINE_STYLE_PROMPT:
            return "\x1b[0;36m";  // Cyan.
        case LINE_STYLE_ERROR:
            return "\x1b[0;31m";  // Red.
        default:
            return "\x1b[0m";
    }
}

/* History */

static struct {
    char *entries[HISTORY_MAX];
    int count;
    char *path;
} history;

// An entry is one line of the file: its line breaks are written as \n and
// its backslashes as two.
static void historyWrite(FILE *file, const char *text) {
    for (; *text != '\0'; text++) {
        if (*text == '\n') {
            fputs("\\n", file);
        } else if (*text == '\\') {
            fputs("\\\\", file);
        } else {
            fputc(*text, file);
        }
    }
    fputc('\n', file);
}

static void historyKeep(char *entry) {
    if (history.count == HISTORY_MAX) {
        free(history.entries[0]);
        memmove(history.entries, history.entries + 1, (HISTORY_MAX - 1) * sizeof(char *));
        history.count--;
    }
    history.entries[history.count++] = entry;
}

void lineHistoryLoad(const char *path) {
    free(history.path);
    history.path = copyText(path, strlen(path));

    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        return;
    }

    char *entry = NULL;
    size_t length = 0;
    size_t capacity = 0;
    int lines = 0;
    for (;;) {
        int c = fgetc(file);
        if (c == EOF || c == '\n') {
            if (length > 0) {
                historyKeep(copyText(entry, length));
                lines++;
            }
            length = 0;
            if (c == EOF) {
                break;
            }
            continue;
        }
        if (c == '\\') {
            c = fgetc(file);
            if (c == EOF) {
                // A backslash at the very end: the last entry ends there.
                if (length > 0) {
                    historyKeep(copyText(entry, length));
                    lines++;
                }
                break;
            }
            if (c == 'n') {
                c = '\n';
            }
        } else if (c < 32) {
            continue;  // Nothing the editor could show.
        }
        if (length + 1 > capacity) {
            capacity = capacity * 2 + 256;
            entry = (char *)grow(entry, capacity);
        }
        entry[length++] = (char)c;
    }
    free(entry);
    fclose(file);

    // The file is only ever added to; cut it back once it has grown to
    // twice what is kept.
    if (lines > 2 * HISTORY_MAX) {
        file = fopen(path, "wb");
        if (file != NULL) {
            for (int i = 0; i < history.count; i++) {
                historyWrite(file, history.entries[i]);
            }
            fclose(file);
        }
    }
}

void lineHistoryAdd(const char *text) {
    // Without the line breaks at its end.
    size_t length = strlen(text);
    while (length > 0 && (text[length - 1] == '\n' || text[length - 1] == '\r')) {
        length--;
    }
    if (strspn(text, " \t\r\n") >= length) {
        return;
    }
    if (history.count > 0 && strlen(history.entries[history.count - 1]) == length &&
        memcmp(history.entries[history.count - 1], text, length) == 0) {
        return;
    }

    char *entry = copyText(text, length);
    historyKeep(entry);

    if (history.path != NULL) {
        FILE *file = fopen(history.path, "ab");
        if (file != NULL) {
            historyWrite(file, entry);
            fclose(file);
        }
    }
}

/* Completions */

struct LineCompletions {
    char **words;
    size_t count;
    size_t capacity;
};

void lineAddCompletion(LineCompletions *completions, const char *word) {
    for (size_t i = 0; i < completions->count; i++) {
        if (strcmp(completions->words[i], word) == 0) {
            return;
        }
    }
    if (completions->count == completions->capacity) {
        completions->capacity = completions->capacity * 2 + 16;
        completions->words = (char **)grow(completions->words, completions->capacity * sizeof(char *));
    }
    completions->words[completions->count++] = copyText(word, strlen(word));
}

static int compareWords(const void *a, const void *b) {
    return strcmp(*(char *const *)a, *(char *const *)b);
}

/* The editor */

typedef struct {
    const LineConfig *config;
    char *text;  // Always ends with a '\0' that length does not count.
    size_t length;
    size_t capacity;
    size_t position;   // Of the cursor, in bytes.
    int cursorRow;     // Screen rows from the top of the drawing to the cursor.
    int historyIndex;  // history.count while the input is not from there.
    char *draft;       // What was typed before going back in the history.
    char *drawn;       // The text of the drawing, NULL when there is none to go by.
    size_t drawnPosition;
} Editor;

static bool isContinuation(char c) {
    return ((unsigned char)c & 0xC0) == 0x80;
}

static bool isWordChar(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || (unsigned char)c >= 0x80;
}

static void insertBytes(Editor *editor, const char *bytes, size_t length) {
    if (editor->length + length + 1 > editor->capacity) {
        editor->capacity = (editor->length + length + 1) * 2;
        editor->text = (char *)grow(editor->text, editor->capacity);
    }
    memmove(editor->text + editor->position + length, editor->text + editor->position, editor->length - editor->position + 1);
    memcpy(editor->text + editor->position, bytes, length);
    editor->length += length;
    editor->position += length;
}

// Deletes the bytes from [start] up to [end] and leaves the cursor there.
static void deleteRange(Editor *editor, size_t start, size_t end) {
    memmove(editor->text + start, editor->text + end, editor->length - end + 1);
    editor->length -= end - start;
    editor->position = start;
}

static void setText(Editor *editor, const char *text) {
    editor->length = 0;
    editor->position = 0;
    editor->text[0] = '\0';
    insertBytes(editor, text, strlen(text));
}

static size_t previousChar(const Editor *editor, size_t position) {
    if (position > 0) {
        position--;
        while (position > 0 && isContinuation(editor->text[position])) {
            position--;
        }
    }
    return position;
}

static size_t nextChar(const Editor *editor, size_t position) {
    if (position < editor->length) {
        position++;
        while (position < editor->length && isContinuation(editor->text[position])) {
            position++;
        }
    }
    return position;
}

static size_t previousWord(const Editor *editor, size_t position) {
    while (position > 0 && !isWordChar(editor->text[position - 1])) {
        position--;
    }
    while (position > 0 && isWordChar(editor->text[position - 1])) {
        position--;
    }
    return position;
}

static size_t nextWord(const Editor *editor, size_t position) {
    while (position < editor->length && !isWordChar(editor->text[position])) {
        position++;
    }
    while (position < editor->length && isWordChar(editor->text[position])) {
        position++;
    }
    return position;
}

// Where the line of the input that holds [position] starts and ends.
static size_t lineStart(const Editor *editor, size_t position) {
    while (position > 0 && editor->text[position - 1] != '\n') {
        position--;
    }
    return position;
}

static size_t lineEnd(const Editor *editor, size_t position) {
    while (position < editor->length && editor->text[position] != '\n') {
        position++;
    }
    return position;
}

// Moves the cursor from its line to the one that starts at [start], keeping
// its column if that line is long enough.
static void moveToLine(Editor *editor, size_t start) {
    size_t column = 0;
    for (size_t i = lineStart(editor, editor->position); i < editor->position; i++) {
        if (!isContinuation(editor->text[i])) {
            column++;
        }
    }

    size_t position = start;
    size_t end = lineEnd(editor, start);
    while (column > 0 && position < end) {
        position = nextChar(editor, position);
        column--;
    }
    editor->position = position;
}

static size_t promptWidth(const char *prompt) {
    size_t width = 0;
    for (; *prompt != '\0'; prompt++) {
        if (!isContinuation(*prompt)) {
            width++;
        }
    }
    return width;
}

static void outputPrompt(Output *output, const Editor *editor, const char *prompt) {
    if (editor->config->colors) {
        outputText(output, lineStyleCode(LINE_STYLE_PROMPT));
        outputText(output, prompt);
        outputText(output, lineStyleCode(LINE_STYLE_PLAIN));
    } else {
        outputText(output, prompt);
    }
}

static void forgetDrawing(Editor *editor) {
    free(editor->drawn);
    editor->drawn = NULL;
}

static void rememberDrawing(Editor *editor) {
    forgetDrawing(editor);
    editor->drawn = (char *)grow(NULL, editor->length + 1);
    memcpy(editor->drawn, editor->text, editor->length + 1);
    editor->drawnPosition = editor->position;
}

// The columns [length] bytes of [text] take.
static int columnsOf(const char *text, size_t length) {
    int columns = 0;
    for (size_t i = 0; i < length; i++) {
        if (!isContinuation(text[i])) {
            columns++;
        }
    }
    return columns;
}

// Whether [text] is drawn in one colour on the prompt's row, with room left.
static bool isOneRow(const Editor *editor, const char *text, int width) {
    const LineConfig *config = editor->config;
    if (config->colors && config->highlight != NULL) {
        return false;
    }
    size_t length = strlen(text);
    for (size_t i = 0; i < length; i++) {
        if ((unsigned char)text[i] < 32 || text[i] == 127) {
            return false;
        }
    }
    return (int)promptWidth(config->prompt) + columnsOf(text, length) < width;
}

static void outputMove(Output *output, int from, int to) {
    if (to < from) {
        outputFormat(output, "\x1b[%dD", from - to);
    } else if (to > from) {
        outputFormat(output, "\x1b[%dC", to - from);
    }
}

// Changes a drawing of one row into the input by writing only what differs:
// a typed character alone, say. A screen reader speaks what is written, so
// the whole row again at every key would be the whole row read again. False
// when the drawing or the input is not that plain.
static bool refreshRow(Editor *editor, int width) {
    if (editor->drawn == NULL || editor->cursorRow != 0 || !isOneRow(editor, editor->drawn, width) ||
        !isOneRow(editor, editor->text, width)) {
        return false;
    }

    size_t same = 0;
    while (editor->drawn[same] != '\0' && editor->drawn[same] == editor->text[same]) {
        same++;
    }
    while (same > 0 && isContinuation(editor->text[same])) {
        same--;
    }

    Output output = {NULL, 0, 0};
    int column = columnsOf(editor->drawn, editor->drawnPosition);
    if (editor->drawn[same] != '\0' || editor->text[same] != '\0') {
        int from = columnsOf(editor->text, same);
        outputMove(&output, column, from);
        if (editor->drawn[same] != '\0') {
            outputText(&output, "\x1b[K");
        }
        outputBytes(&output, editor->text + same, editor->length - same);
        column = columnsOf(editor->text, editor->length);
    }
    outputMove(&output, column, columnsOf(editor->text, editor->position));

    rememberDrawing(editor);
    outputFlush(&output);
    return true;
}

// Draws the input over its previous drawing and puts the terminal's cursor
// where the editor's is. Lines that do not fit the window are broken by the
// editor itself, so that it always knows which row the cursor is on.
static void refresh(Editor *editor) {
    const LineConfig *config = editor->config;
    Output output = {NULL, 0, 0};

    int width = terminalWidth();
    if (width < 20) {
        width = 20;
    }
    if (refreshRow(editor, width)) {
        return;
    }

    // Back to the top of the previous drawing, which is wiped.
    if (editor->cursorRow > 0) {
        outputFormat(&output, "\x1b[%dA", editor->cursorRow);
    }
    outputText(&output, "\r\x1b[J");

    unsigned char *styles = NULL;
    if (config->colors && config->highlight != NULL && editor->length > 0) {
        styles = (unsigned char *)grow(NULL, editor->length);
        memset(styles, LINE_STYLE_PLAIN, editor->length);
        config->highlight(editor->text, editor->length, styles, config->data);
    }

    int row = 0;
    int column = (int)promptWidth(config->prompt);
    int cursorRow = 0;
    int cursorColumn = 0;
    int style = LINE_STYLE_PLAIN;
    outputPrompt(&output, editor, config->prompt);

    for (size_t i = 0; i <= editor->length; i++) {
        char c = editor->text[i];

        if (!isContinuation(c) && column >= width) {
            outputText(&output, "\r\n");
            row++;
            column = 0;
        }
        if (i == editor->position) {
            cursorRow = row;
            cursorColumn = column;
        }
        if (i == editor->length) {
            break;
        }

        if (c == '\n') {
            if (style != LINE_STYLE_PLAIN) {
                outputText(&output, lineStyleCode(LINE_STYLE_PLAIN));
            }
            outputText(&output, "\r\n");
            outputPrompt(&output, editor, config->continuation);
            if (style != LINE_STYLE_PLAIN) {
                outputText(&output, lineStyleCode((LineStyle)style));
            }
            row++;
            column = (int)promptWidth(config->continuation);
            continue;
        }

        if (styles != NULL && styles[i] != style && !isContinuation(c)) {
            style = styles[i];
            outputText(&output, lineStyleCode((LineStyle)style));
        }

        if ((unsigned char)c < 32 || c == 127) {
            c = ' ';  // Nothing a terminal should be sent.
        }
        outputBytes(&output, &c, 1);
        if (!isContinuation(c)) {
            column++;
        }
    }
    free(styles);

    if (style != LINE_STYLE_PLAIN) {
        outputText(&output, lineStyleCode(LINE_STYLE_PLAIN));
    }

    // From the end of the drawing back to the cursor.
    if (row > cursorRow) {
        outputFormat(&output, "\x1b[%dA", row - cursorRow);
    }
    outputText(&output, "\r");
    if (cursorColumn > 0) {
        outputFormat(&output, "\x1b[%dC", cursorColumn);
    }

    editor->cursorRow = cursorRow;
    rememberDrawing(editor);
    outputFlush(&output);
}

// Leaves the drawing as it is, with the cursor on a new row under it.
static void leaveDrawing(Editor *editor, const char *last) {
    editor->position = editor->length;
    refresh(editor);
    Output output = {NULL, 0, 0};
    outputText(&output, last);
    outputText(&output, "\r\n");
    outputFlush(&output);
    editor->cursorRow = 0;
    forgetDrawing(editor);
}

static bool isBlankRange(const Editor *editor, size_t start, size_t end) {
    for (size_t i = start; i < end; i++) {
        if (editor->text[i] != ' ' && editor->text[i] != '\t') {
            return false;
        }
    }
    return true;
}

// Whether Enter sends the input off: when it is finished, and also on an
// empty last line, which gives up on input that is not.
static bool shouldSubmit(const Editor *editor) {
    if (editor->config->isComplete == NULL) {
        return true;
    }
    size_t start = lineStart(editor, editor->position);
    if (lineEnd(editor, editor->position) == editor->length && isBlankRange(editor, start, editor->length)) {
        return true;
    }
    return editor->config->isComplete(editor->text, editor->config->data);
}

// Starts a new line at the cursor, indented like the line it leaves, and
// one step further after an opening bracket.
static void newLine(Editor *editor) {
    size_t start = lineStart(editor, editor->position);
    size_t indent = 0;
    while (start + indent < editor->position && editor->text[start + indent] == ' ') {
        indent++;
    }

    size_t last = editor->position;
    while (last > start && editor->text[last - 1] == ' ') {
        last--;
    }
    if (last > start && strchr("{([", editor->text[last - 1]) != NULL) {
        indent += INDENT_WIDTH;
    }

    insertBytes(editor, "\n", 1);
    for (size_t i = 0; i < indent; i++) {
        insertBytes(editor, " ", 1);
    }
}

static void insertIndent(Editor *editor) {
    size_t column = editor->position - lineStart(editor, editor->position);
    size_t count = INDENT_WIDTH - column % INDENT_WIDTH;
    for (size_t i = 0; i < count; i++) {
        insertBytes(editor, " ", 1);
    }
}

// Completes the word at the cursor: all the way when only one word fits, as
// far as the candidates agree when several do, and lists them when that
// adds nothing.
static void complete(Editor *editor) {
    const LineConfig *config = editor->config;
    LineCompletions completions = {NULL, 0, 0};
    size_t wordStart = editor->position;
    config->complete(editor->text, editor->position, &wordStart, &completions, config->data);

    if (completions.count > 0 && wordStart <= editor->position) {
        qsort(completions.words, completions.count, sizeof(char *), compareWords);

        // Sorted, so what the first and the last have in common, all have.
        const char *first = completions.words[0];
        const char *last = completions.words[completions.count - 1];
        size_t common = 0;
        while (first[common] != '\0' && first[common] == last[common]) {
            common++;
        }

        size_t typed = editor->position - wordStart;
        if (common > typed) {
            deleteRange(editor, wordStart, editor->position);
            insertBytes(editor, first, common);
        } else if (completions.count > 1) {
            size_t position = editor->position;
            leaveDrawing(editor, "");
            editor->position = position;

            Output output = {NULL, 0, 0};
            size_t width = (size_t)terminalWidth();
            size_t column = 0;
            for (size_t i = 0; i < completions.count; i++) {
                size_t length = strlen(completions.words[i]);
                if (column > 0 && column + length + 2 > width) {
                    outputText(&output, "\r\n");
                    column = 0;
                }
                if (column > 0) {
                    outputText(&output, "  ");
                    column += 2;
                }
                outputText(&output, completions.words[i]);
                column += length;
            }
            outputText(&output, "\r\n");
            outputFlush(&output);
        }
    }

    for (size_t i = 0; i < completions.count; i++) {
        free(completions.words[i]);
    }
    free(completions.words);
}

// Replaces the input with the history entry at [index], or with what was
// being typed when index is one past the last.
static void showHistory(Editor *editor, int index) {
    if (editor->historyIndex == history.count) {
        free(editor->draft);
        editor->draft = copyText(editor->text, editor->length);
    }
    editor->historyIndex = index;
    const char *text = index == history.count ? editor->draft : history.entries[index];
    setText(editor, text != NULL ? text : "");
}

static void moveUp(Editor *editor) {
    size_t start = lineStart(editor, editor->position);
    if (start > 0) {
        moveToLine(editor, lineStart(editor, start - 1));
    } else if (editor->historyIndex > 0) {
        showHistory(editor, editor->historyIndex - 1);
    }
}

static void moveDown(Editor *editor) {
    size_t end = lineEnd(editor, editor->position);
    if (end < editor->length) {
        moveToLine(editor, end + 1);
    } else if (editor->historyIndex < history.count) {
        showHistory(editor, editor->historyIndex + 1);
    }
}

// A typed character: a byte of 32 or more, with the rest of its bytes read
// here when it takes several in UTF-8.
static void insertCharacter(Editor *editor, int key) {
    char bytes[4];
    size_t length = 0;
    bytes[length++] = (char)key;
    size_t expected = key >= 0xF0 ? 4 : key >= 0xE0 ? 3
                                    : key >= 0xC0   ? 2
                                                    : 1;
    while (length < expected) {
        int byte = readByte();
        if (byte < 0) {
            break;
        }
        bytes[length++] = (char)byte;
    }

    // A closing brace that starts its line goes back one indent step.
    if (key == '}' && !inputPending(0)) {
        size_t start = lineStart(editor, editor->position);
        if (editor->position - start >= INDENT_WIDTH && isBlankRange(editor, start, editor->position)) {
            deleteRange(editor, editor->position - INDENT_WIDTH, editor->position);
        }
    }

    insertBytes(editor, bytes, length);
}

static bool abandoned = false;

bool lineAbandoned(void) {
    return abandoned;
}

char *lineRead(const LineConfig *config) {
    abandoned = false;
    if (!lineInteractive() || !enterRawMode()) {
        return NULL;
    }

    Editor editor;
    editor.config = config;
    editor.capacity = 256;
    editor.text = (char *)grow(NULL, editor.capacity);
    editor.text[0] = '\0';
    editor.length = 0;
    editor.position = 0;
    editor.cursorRow = 0;
    editor.historyIndex = history.count;
    editor.draft = NULL;
    editor.drawn = NULL;
    editor.drawnPosition = 0;

    bool done = false;
    bool ended = false;
    refresh(&editor);

    while (!done) {
        int key = readKey();

        // Input that arrives faster than anyone types is pasted: its line
        // breaks and tabs are text, not Enter and completion.
        bool pasted = inputPending(0);

        switch (key) {
            case KEY_END_OF_INPUT:
                done = ended = true;
                break;

            case KEY_ENTER:
            case KEY_LINE_FEED:
                if (pasted) {
                    insertBytes(&editor, "\n", 1);
                } else if (shouldSubmit(&editor)) {
                    done = true;
                } else {
                    newLine(&editor);
                }
                break;

            case KEY_TAB:
                if (pasted || config->complete == NULL ||
                    isBlankRange(&editor, lineStart(&editor, editor.position), editor.position)) {
                    insertIndent(&editor);
                } else {
                    complete(&editor);
                }
                break;

            case KEY_CTRL_C:
                // Abandons the input.
                abandoned = true;
                leaveDrawing(&editor, "^C");
                editor.length = 0;
                editor.text[0] = '\0';
                restoreTerminal();
                free(editor.draft);
                return editor.text;

#ifdef _WIN32
            case KEY_CTRL_Z:  // What ends the input in the Windows console.
                if (editor.length == 0) {
                    done = ended = true;
                }
                break;
#endif

            case KEY_CTRL_D:
                // Ends the input when there is none, as on a plain terminal.
                if (editor.length == 0) {
                    done = ended = true;
                } else {
                    deleteRange(&editor, editor.position, nextChar(&editor, editor.position));
                }
                break;

            case KEY_BACKSPACE:
            case KEY_CTRL_H: {
                // Inside the indentation, back one indent step.
                size_t start = lineStart(&editor, editor.position);
                size_t column = editor.position - start;
                size_t from = previousChar(&editor, editor.position);
                if (column > 0 && isBlankRange(&editor, start, editor.position)) {
                    from = start + (column - 1) / INDENT_WIDTH * INDENT_WIDTH;
                }
                deleteRange(&editor, from, editor.position);
                break;
            }

            case KEY_DELETE:
                deleteRange(&editor, editor.position, nextChar(&editor, editor.position));
                break;
            case KEY_DELETE_WORD:
                deleteRange(&editor, editor.position, nextWord(&editor, editor.position));
                break;
            case KEY_CTRL_W:
                deleteRange(&editor, previousWord(&editor, editor.position), editor.position);
                break;
            case KEY_CTRL_U:
                deleteRange(&editor, lineStart(&editor, editor.position), editor.position);
                break;
            case KEY_CTRL_K:
                deleteRange(&editor, editor.position, lineEnd(&editor, editor.position));
                break;

            case KEY_LEFT:
            case KEY_CTRL_B:
                editor.position = previousChar(&editor, editor.position);
                break;
            case KEY_RIGHT:
            case KEY_CTRL_F:
                editor.position = nextChar(&editor, editor.position);
                break;
            case KEY_WORD_LEFT:
                editor.position = previousWord(&editor, editor.position);
                break;
            case KEY_WORD_RIGHT:
                editor.position = nextWord(&editor, editor.position);
                break;
            case KEY_HOME:
            case KEY_CTRL_A:
                editor.position = lineStart(&editor, editor.position);
                break;
            case KEY_END:
            case KEY_CTRL_E:
                editor.position = lineEnd(&editor, editor.position);
                break;
            case KEY_UP:
            case KEY_CTRL_P:
                moveUp(&editor);
                break;
            case KEY_DOWN:
            case KEY_CTRL_N:
                moveDown(&editor);
                break;

            case KEY_CTRL_L: {
                Output output = {NULL, 0, 0};
                outputText(&output, "\x1b[H\x1b[2J");
                outputFlush(&output);
                editor.cursorRow = 0;
                forgetDrawing(&editor);
                break;
            }

            default:
                if (key >= 32 && key < 256) {
                    insertCharacter(&editor, key);
                }
                break;
        }

        // Drawing every step of a paste would only slow it down.
        if (!done && !inputPending(0)) {
            refresh(&editor);
        }
    }

    leaveDrawing(&editor, "");
    restoreTerminal();
    free(editor.draft);

    if (ended) {
        free(editor.text);
        return NULL;
    }
    return editor.text;
}
