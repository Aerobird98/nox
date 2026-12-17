/* nox fmt: Nox source written the one way.

   The formatter works on the lexer's tokens, not on a syntax tree, so it
   formats any source the lexer reads, even one with a mistake the
   compiler would stop at. It keeps the lines as they were broken and
   changes only the space around the tokens:

   - every line is indented two spaces per bracket it is inside of, and at
     most one more than the line that opened it; a statement that goes on
     over more lines gets one more on the lines after the first;
   - between two tokens on a line there is one space or none, by what they
     are (none after "(", "[" and "." or before ")", "]", "," and ";", one
     around a binary operator, ...);
   - comments stay where they were; comments at the end of lines that
     follow each other are lined up two spaces after the longest code;
   - at most one empty line in a row, none at the start or the end, and no
     space at the end of a line.

   The tokens of the result are compared with those of the source before
   it is given back, so formatting cannot change what a script means.
*/

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "lexer.h"
#include "memory.h"
#include "vm.h"

#define FORMAT_INDENT 2      // Spaces per level.
#define FORMAT_COMMENT_GAP 2 // Spaces between code and the comment after it.

// A token, or a whole string with the interpolations in it (written as it
// was: a string is never changed).
typedef struct {
    TokenType type;
    const char *start;
    const char *end;
    int line;
} Piece;

// A line of the result. Its code and its comment are in Format.text.
typedef struct {
    int indent;          // Levels.
    int base;            // Levels without those of a statement going on.
    size_t code;         // Where its code starts in the text,
    size_t codeLength;   // and how long it is.
    size_t comment;      // The comment at its end, if commentLength > 0.
    size_t commentLength;
    bool blank;          // An empty line.
    bool multiline;      // Its code goes over more lines (a long string): never lined up.
    bool follows;        // Only a comment, going on with the one at the end of the line before.
} FormatLine;

// A bracket still open: the indent of the line it was opened on.
typedef struct {
    TokenType type;
    int indent;
} FormatOpen;

typedef struct {
    VM *vm;
    const char *source;
    char *text;
    size_t length, capacity;
    FormatLine *lines;
    int count, lineCapacity;
    FormatOpen *open;
    int depth, openCapacity;
    bool started;    // A line with something on it is being written.
    Piece last;      // The code piece before, wherever it was;
    Piece beforeLast;  // and the one before that.
    bool lastUnary;  // Whether last is a prefix operator glued to what follows.
    bool lastGlued;  // Whether last was written right after the piece before it.
    int commentColumn;  // Where the comment at the end of the line before was in the source; -1: none.
} Format;

static void *formatGrow(Format *format, void *items, int *capacity, size_t size) {
    *capacity = *capacity < 16 ? 16 : *capacity * 2;
    return noxRawReallocate(format->vm, items, size * (size_t)*capacity);
}

static void formatPut(Format *format, const char *chars, size_t length) {
    if (format->text == NULL || format->length + length + 1 > format->capacity) {
        format->capacity = (format->length + length + 1) * 2;
        format->text = (char *)noxRawReallocate(format->vm, format->text, format->capacity);
        if (format->text == NULL) {
            format->length = format->capacity = 0;  // Out of memory: the token check fails.
            return;
        }
    }
    memcpy(format->text + format->length, chars, length);
    format->length += length;
    format->text[format->length] = '\0';
}

/* Reading the source. */

// The next piece; false at a token the lexer refuses, in [error].
static bool formatNextPiece(Lexer *lexer, Piece *piece, Token *error) {
    Token token = noxLexToken(lexer);
    piece->type = token.type;
    piece->start = token.chars;
    piece->end = token.chars + token.length;
    piece->line = token.line;
    if (token.type == TOKEN_ERROR) {
        *error = token;
        return false;
    }
    if (token.type != TOKEN_INTERPOLATION) {
        return true;
    }
    // "a %(b) c" comes as INTERPOLATION "a %(", b, STRING ") c""; a piece
    // that starts with ")" goes on with the string around it.
    for (int open = 1; open > 0;) {
        token = noxLexToken(lexer);
        if (token.type == TOKEN_ERROR) {
            *error = token;
            return false;
        }
        if (token.type == TOKEN_EOF) {
            error->chars = "Unterminated string.";
            error->length = (int)strlen(error->chars);
            error->line = token.line;
            return false;
        }
        if (token.type == TOKEN_INTERPOLATION && token.chars[0] != ')') {
            open++;
        } else if (token.type == TOKEN_STRING && token.chars[0] == ')') {
            open--;
        }
        piece->end = token.chars + token.length;
    }
    piece->type = TOKEN_STRING;
    return true;
}

static bool isOpener(TokenType type) {
    return type == TOKEN_LEFT_PAREN || type == TOKEN_LEFT_BRACKET || type == TOKEN_LEFT_BRACE;
}

static bool isCloser(TokenType type) {
    return type == TOKEN_RIGHT_PAREN || type == TOKEN_RIGHT_BRACKET || type == TOKEN_RIGHT_BRACE;
}

// Whether a value can end with it: a minus after it subtracts, and a
// paren or bracket right after it calls or indexes.
static bool endsValue(TokenType type) {
    switch (type) {
        case TOKEN_IDENTIFIER:
        case TOKEN_NUMBER:
        case TOKEN_STRING:
        case TOKEN_TRUE:
        case TOKEN_FALSE:
        case TOKEN_NIL:
        case TOKEN_RIGHT_PAREN:
        case TOKEN_RIGHT_BRACKET:
        case TOKEN_RIGHT_BRACE:
            return true;
        default:
            return false;
    }
}

/* The lines. */

static bool formatAligns(const FormatLine *line);

// The column [at] is in, in characters, in [source].
static int formatColumn(const char *source, const char *at) {
    int column = 0;
    for (const char *c = at; c > source && c[-1] != '\n'; c--) {
        column += ((unsigned char)c[-1] & 0xC0) != 0x80;
    }
    return column;
}

static FormatLine *formatCurrent(Format *format) {
    return &format->lines[format->count - 1];
}

static FormatLine *formatAddLine(Format *format) {
    if (format->count == format->lineCapacity) {
        format->lines = (FormatLine *)formatGrow(format, format->lines, &format->lineCapacity, sizeof(FormatLine));
    }
    FormatLine *line = &format->lines[format->count++];
    memset(line, 0, sizeof(*line));
    line->code = format->length;
    return line;
}

// Starts a line at [indent] ([base] without a statement going on), after
// an empty one if [blank] (never first).
static void formatStartLine(Format *format, bool blank, int indent, int base) {
    if (blank && format->count > 0) {
        formatAddLine(format)->blank = true;
    }
    FormatLine *line = formatAddLine(format);
    line->indent = indent;
    line->base = base;
    format->started = true;
    format->commentColumn = -1;
}

// Adds to the code of the current line, after a space if [space].
static void formatAddCode(Format *format, const char *chars, size_t length, bool space) {
    FormatLine *line = formatCurrent(format);
    if (space && line->codeLength > 0) {
        formatPut(format, " ", 1);
        line->codeLength++;
    }
    formatPut(format, chars, length);
    line->codeLength += length;
    if (memchr(chars, '\n', length) != NULL) {
        line->multiline = true;
    }
}

// The indent of a new line that starts with a piece of [type], without
// what a statement going on adds.
static int formatBase(const Format *format, TokenType type) {
    const FormatOpen *top = format->depth > 0 ? &format->open[format->depth - 1] : NULL;
    if (top == NULL) {
        return 0;
    }
    return isCloser(type) ? top->indent : top->indent + 1;
}

// What a statement going on over more lines adds to the indent of the
// lines after its first: two levels, so that it stands apart from the
// block it may open (a brace on a line of its own opens one). Inside
// parens and brackets the brackets tell.
static int formatGoesOn(const Format *format, TokenType type) {
    const FormatOpen *top = format->depth > 0 ? &format->open[format->depth - 1] : NULL;
    bool statements = top == NULL || top->type == TOKEN_LEFT_BRACE;
    TokenType last = format->last.type;
    bool ended = format->last.start == NULL || last == TOKEN_SEMICOLON || last == TOKEN_LEFT_BRACE ||
                 last == TOKEN_RIGHT_BRACE;
    return statements && !ended && !isCloser(type) && type != TOKEN_LEFT_BRACE ? 2 : 0;
}

// Whether one space goes between the code before and [piece] on a line;
// [spaced] is whether the source had one.
static bool formatSpace(const Format *format, const Piece *piece, bool spaced) {
    TokenType before = format->last.type;
    TokenType type = piece->type;
    switch (type) {
        case TOKEN_RIGHT_PAREN:
        case TOKEN_RIGHT_BRACKET:
        case TOKEN_COMMA:
        case TOKEN_SEMICOLON:
        case TOKEN_DOT:
        case TOKEN_ARROW:
            return false;
        default:
            break;
    }
    if (type == TOKEN_COLON || before == TOKEN_COLON) {
        return spaced;  // Slices and formats: as it was written.
    }
    if (before == TOKEN_LEFT_PAREN || before == TOKEN_LEFT_BRACKET || before == TOKEN_DOT || before == TOKEN_ARROW) {
        return false;
    }
    if (format->lastUnary) {
        return false;
    }
    if (type == TOKEN_RIGHT_BRACE) {
        return before != TOKEN_LEFT_BRACE;
    }
    if (type == TOKEN_LEFT_PAREN || type == TOKEN_LEFT_BRACKET) {
        // A call, an index, or a function's parameters (fun f(, fun(, fun +().
        if (before == TOKEN_FUN || format->beforeLast.type == TOKEN_FUN) {
            return false;
        }
        return !endsValue(before);
    }
    return true;
}

// Whether [count] pieces written together would read as other tokens
// (- and = as -=, . and . as .., 1 . 5 as 1.5, two names as one).
static bool formatJoins(const Piece *const *pieces, int count) {
    char both[128];
    int length = 0;
    for (int i = 0; i < count; i++) {
        const Piece *piece = pieces[i];
        if (piece->start == NULL || piece->type == TOKEN_ERROR) {
            return false;  // Nothing before, or a comment (ERROR) between.
        }
        int size = (int)(piece->end - piece->start);
        if (length + size >= (int)sizeof(both)) {
            return true;
        }
        memcpy(both + length, piece->start, (size_t)size);
        length += size;
    }
    both[length] = '\0';
    Lexer lexer;
    noxInitLexer(&lexer, both);
    for (int i = 0; i < count; i++) {
        Token token = noxLexToken(&lexer);
        if (token.type == TOKEN_INTERPOLATION || pieces[i]->type == TOKEN_STRING) {
            return false;  // A string ends and starts with its quote.
        }
        if (token.type != pieces[i]->type || token.length != (int)(pieces[i]->end - pieces[i]->start)) {
            return true;
        }
    }
    return false;
}

// Whether [piece], after the code before, is a prefix operator glued to
// what follows it.
static bool formatIsUnary(const Format *format, const Piece *piece) {
    switch (piece->type) {
        case TOKEN_BANG:
        case TOKEN_HASHTAG:
        case TOKEN_TILDE:
            return true;
        case TOKEN_MINUS:
            return format->last.start == NULL || !endsValue(format->last.type);
        default:
            return false;
    }
}

// Writes [piece], on a new line if [newLine] (after an empty one if
// [blank]).
static void formatPiece(Format *format, const Piece *piece, bool newLine, bool blank, bool spaced) {
    bool glued = false;
    if (newLine || !format->started) {
        int base = formatBase(format, piece->type);
        formatStartLine(format, blank, base + formatGoesOn(format, piece->type), base);
        formatAddCode(format, piece->start, (size_t)(piece->end - piece->start), false);
    } else {
        // Glued to the code before, it must not read as other tokens; nor
        // the piece before that, when those two are glued too.
        const Piece *pair[] = {&format->last, piece};
        const Piece *three[] = {&format->beforeLast, &format->last, piece};
        bool space = formatSpace(format, piece, spaced) || formatJoins(pair, 2) ||
                     (format->lastGlued && formatJoins(three, 3));
        formatAddCode(format, piece->start, (size_t)(piece->end - piece->start), space);
        glued = !space;
    }
    if (isOpener(piece->type)) {
        if (format->depth == format->openCapacity) {
            format->open = (FormatOpen *)formatGrow(format, format->open, &format->openCapacity, sizeof(FormatOpen));
        }
        // A block a statement opens is as deep as the statement's start.
        const FormatLine *line = formatCurrent(format);
        int indent = piece->type == TOKEN_LEFT_BRACE ? line->base : line->indent;
        format->open[format->depth++] = (FormatOpen){piece->type, indent};
    } else if (isCloser(piece->type) && format->depth > 0) {
        format->depth--;
    }
    format->lastUnary = formatIsUnary(format, piece);
    format->lastGlued = glued;
    format->beforeLast = format->last;
    format->last = *piece;
}

// The comments and line breaks between two pieces, from [from] to [to];
// returns how many lines it broke after the last comment, and whether there
// was a space right before [to] in [spaced].
static int formatGap(Format *format, const char *from, const char *to, bool *spaced) {
    int breaks = 0;
    *spaced = false;
    for (const char *c = from; c < to;) {
        if (*c == '\n') {
            breaks++;
            *spaced = false;
            c++;
            continue;
        }
        if (*c != '/') {
            *spaced = true;  // A space, a tab or a carriage return.
            c++;
            continue;
        }
        const char *start = c;
        if (c[1] == '/') {
            while (c < to && *c != '\n') {
                c++;
            }
        } else {
            // A block comment; they nest.
            int nesting = 0;
            do {
                if (c[0] == '/' && c[1] == '*') {
                    nesting++;
                    c += 2;
                } else if (c[0] == '*' && c[1] == '/') {
                    nesting--;
                    c += 2;
                } else {
                    c++;
                }
            } while (nesting > 0 && c < to);
        }
        const char *end = c;
        while (end > start && (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\r')) {
            end--;
        }
        size_t length = (size_t)(end - start);
        int column = formatColumn(format->source, start);
        FormatLine *line = format->count > 0 ? formatCurrent(format) : NULL;
        if (breaks == 0 && format->started && start[1] == '/') {
            // A comment at the end of a line of code.
            line->comment = format->length;
            line->commentLength = length;
            formatPut(format, start, length);
            format->commentColumn = column;
        } else if (breaks == 1 && start[1] == '/' && column == format->commentColumn && formatAligns(line)) {
            // It goes on with that comment: lined up with it.
            line = formatAddLine(format);
            line->follows = true;
            line->comment = format->length;
            line->commentLength = length;
            formatPut(format, start, length);
        } else if (breaks == 0 && format->started) {
            formatAddCode(format, start, length, true);
            format->last.type = TOKEN_ERROR;  // Code after it gets a space.
            format->lastUnary = false;
        } else {
            // A comment on a line of its own, as deep as a statement there.
            const FormatOpen *top = format->depth > 0 ? &format->open[format->depth - 1] : NULL;
            int indent = top != NULL ? top->indent + 1 : 0;
            formatStartLine(format, breaks > 1, indent, indent);
            formatAddCode(format, start, length, false);
        }
        breaks = 0;
        *spaced = false;
    }
    return breaks;
}

/* Writing the result. */

// How many characters wide [length] bytes of UTF-8 are.
static size_t formatWidth(const char *chars, size_t length) {
    size_t width = 0;
    for (size_t i = 0; i < length; i++) {
        width += ((unsigned char)chars[i] & 0xC0) != 0x80;
    }
    return width;
}

static size_t formatCodeWidth(const Format *format, const FormatLine *line) {
    return (size_t)line->indent * FORMAT_INDENT + formatWidth(format->text + line->code, line->codeLength);
}

// Whether the comment at the end of [line] is lined up with those of the
// lines around it.
static bool formatAligns(const FormatLine *line) {
    return line != NULL && !line->blank && line->commentLength > 0 && (line->codeLength > 0 || line->follows) &&
           !line->multiline;
}

static void formatSpaces(Format *out, size_t count) {
    static const char spaces[] = "                                ";
    while (count > 0) {
        size_t some = count < sizeof(spaces) - 1 ? count : sizeof(spaces) - 1;
        formatPut(out, spaces, some);
        count -= some;
    }
}

// The lines as text, into [out].
static void formatWrite(const Format *format, Format *out) {
    int first = 0, last = format->count - 1;
    while (first <= last && format->lines[first].blank) {
        first++;
    }
    while (last >= first && format->lines[last].blank) {
        last--;
    }
    size_t column = 0;  // Where the comments of the lines lined up start.
    for (int i = first; i <= last; i++) {
        const FormatLine *line = &format->lines[i];
        if (line->blank) {
            if (!format->lines[i - 1].blank) {
                formatPut(out, "\n", 1);
            }
            continue;
        }
        if (formatAligns(line) && (i == first || !formatAligns(&format->lines[i - 1]))) {
            column = 0;
            for (int j = i; j <= last && formatAligns(&format->lines[j]); j++) {
                if (format->lines[j].follows) {
                    continue;
                }
                size_t width = formatCodeWidth(format, &format->lines[j]);
                column = width > column ? width : column;
            }
            column += FORMAT_COMMENT_GAP;
        }
        if (line->codeLength > 0) {
            formatSpaces(out, (size_t)line->indent * FORMAT_INDENT);
            formatPut(out, format->text + line->code, line->codeLength);
        }
        if (line->commentLength > 0) {
            size_t width = line->follows ? 0 : formatCodeWidth(format, line);
            formatSpaces(out, formatAligns(line) ? column - width : FORMAT_COMMENT_GAP);
            formatPut(out, format->text + line->comment, line->commentLength);
        }
        formatPut(out, "\n", 1);
    }
}

// Whether [a] and [b] have the same tokens.
static bool formatSameTokens(const char *a, const char *b) {
    Lexer first, second;
    noxInitLexer(&first, a);
    noxInitLexer(&second, b);
    for (;;) {
        Piece x, y;
        Token error;
        if (!formatNextPiece(&first, &x, &error) || !formatNextPiece(&second, &y, &error)) {
            return false;
        }
        if (x.type != y.type || x.end - x.start != y.end - y.start || memcmp(x.start, y.start, (size_t)(x.end - x.start)) != 0) {
            return false;
        }
        if (x.type == TOKEN_EOF) {
            return true;
        }
    }
}

static void formatFree(Format *format) {
    noxRawReallocate(format->vm, format->text, 0);
    noxRawReallocate(format->vm, format->lines, 0);
    noxRawReallocate(format->vm, format->open, 0);
}

static void formatFail(NoxVM *vm, int line, const char *format, ...) {
    char message[256];
    int length = snprintf(message, sizeof(message), "line %d: ", line);
    va_list args;
    va_start(args, format);
    vsnprintf(message + length, sizeof(message) - (size_t)length, format, args);
    va_end(args);
    nox_push_string(vm, message);
}

bool nox_format(NoxVM *vm, const char *source) {
    Format format;
    memset(&format, 0, sizeof(format));
    format.vm = vm;
    format.source = source;
    format.commentColumn = -1;
    Lexer lexer;
    noxInitLexer(&lexer, source);
    const char *end = source;
    for (;;) {
        Piece piece;
        Token error;
        if (!formatNextPiece(&lexer, &piece, &error)) {
            formatFree(&format);
            formatFail(vm, error.line, "%.*s", error.length, error.chars);
            return false;
        }
        bool spaced;
        int breaks = formatGap(&format, end, piece.start, &spaced);
        if (piece.type == TOKEN_EOF) {
            break;
        }
        formatPiece(&format, &piece, breaks > 0, breaks > 1, spaced);
        end = piece.end;
    }

    Format out;
    memset(&out, 0, sizeof(out));
    out.vm = vm;
    formatWrite(&format, &out);
    formatFree(&format);
    const char *result = out.text != NULL ? out.text : "";
    if (!formatSameTokens(source, result)) {
        formatFree(&out);
        formatFail(vm, 1, "the formatter would have changed the code (a bug in it)");
        return false;
    }
    nox_push_lstring(vm, result, out.length);
    formatFree(&out);
    return true;
}
