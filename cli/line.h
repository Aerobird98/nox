/* A small line editor for the REPL: editing, history, multi-line input,
   completion and colors on a terminal, with no dependencies. It knows
   nothing about Nox; the REPL plugs the language in through LineConfig. */

#ifndef nox_cli_line_h
#define nox_cli_line_h

#include <stdbool.h>
#include <stddef.h>

// What a byte of the input is, for coloring it.
typedef enum {
    LINE_STYLE_PLAIN,
    LINE_STYLE_KEYWORD,
    LINE_STYLE_STRING,
    LINE_STYLE_NUMBER,
    LINE_STYLE_COMMENT,
    LINE_STYLE_PROMPT,
    LINE_STYLE_ERROR,
} LineStyle;

// The candidates a completion callback collects.
typedef struct LineCompletions LineCompletions;

typedef struct {
    const char *prompt;        // In front of the first line.
    const char *continuation;  // In front of the lines after it.
    bool colors;

    // Whether Enter sends [text] off or starts another line of it. Without
    // this every Enter sends.
    bool (*isComplete)(const char *text, void *data);

    // Fills styles[0..length) with the LineStyle of each byte of [text].
    void (*highlight)(const char *text, size_t length, unsigned char *styles, void *data);

    // Completes the word that ends at [position]: sets [wordStart] to where
    // that word begins and adds every word that could replace it.
    void (*complete)(const char *text, size_t position, size_t *wordStart, LineCompletions *completions, void *data);

    void *data;  // Passed to the callbacks.
} LineConfig;

// Whether input and output are a terminal the editor can drive. When they
// are, this also prepares the terminal for colors (on Windows, where that
// has to be asked for), until the program exits.
bool lineInteractive(void);

// Reads one piece of input, which may hold several lines. Returns it in
// memory the caller frees (an empty string when the input was abandoned
// with Ctrl+C), or NULL at the end of the input.
char *lineRead(const LineConfig *config);

// Whether the input lineRead gave last was abandoned with Ctrl+C, for a
// program to which an empty line says something too.
bool lineAbandoned(void);

// The escape sequence that switches output to [style], for a program that
// colors what it prints itself.
const char *lineStyleCode(LineStyle style);

void lineAddCompletion(LineCompletions *completions, const char *word);

// Loads the history kept in the file at [path] and keeps adding to it.
void lineHistoryLoad(const char *path);
void lineHistoryAdd(const char *text);

#endif
