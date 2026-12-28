/* nox fmt: Nox source written the one way. */

#include <stdio.h>
#include <string.h>

#include "lexer.h"
#include "memory.h"
#include "vm.h"

#define FORMAT_INDENT 2      // Spaces per level.
#define FORMAT_COMMENT_GAP 2 // Spaces between code and the comment after it.

// A line of the result.
typedef struct {
    int indent;          // Levels.
    int base;            // Levels without those of a statement going on.
    int code;            // Where its code starts in Format.code,
    int codeLength;      // and how long it is.
    const char *comment; // The comment at its end, in the source; NULL: none.
    int commentLength;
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
    TextBuffer code;  // The code of the lines.
    LIST(FormatLine) lines;
    LIST(FormatOpen) open;
    bool started;    // A line with something on it is being written.
    Piece last;      // The code piece before, wherever it was;
    Piece beforeLast;  // and the one before that.
    bool lastUnary;  // Whether last is a prefix operator glued to what follows.
    bool lastGlued;  // Whether last was written right after the piece before it.
    int commentColumn;  // Where the comment at the end of the line before was in the source; -1: none.
    const char *newline;  // How the source ends its lines: "\r\n" if the first break between code does (Windows), else "\n"; NULL until one is seen.
} Format;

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

// How many characters wide [length] bytes of UTF-8 are.
static int formatWidth(const char *chars, int length) {
    int width = 0;
    for (int i = 0; i < length; i++) {
        width += ((unsigned char)chars[i] & 0xC0) != 0x80;
    }
    return width;
}

// The column [at] is in, in characters, in [source].
static int formatColumn(const char *source, const char *at) {
    const char *start = at;
    while (start > source && start[-1] != '\n') {
        start--;
    }
    return formatWidth(start, (int)(at - start));
}

// Whether the comment at the end of [line] is lined up with those of the
// lines around it.
static bool formatAligns(const FormatLine *line) {
    return line->comment != NULL && (line->codeLength > 0 || line->follows) && !line->multiline;
}

static FormatLine *formatCurrent(Format *format) {
    return &format->lines.values[format->lines.count - 1];
}

static FormatLine *formatAddLine(Format *format) {
    FormatLine *line = ADD(format->vm, FormatLine, format->lines);
    line->code = format->code.length;
    return line;
}

// Starts a line at [indent] ([base] without a statement going on), after
// an empty one if [blank] (never first).
static void formatStartLine(Format *format, bool blank, int indent, int base) {
    if (blank && format->lines.count > 0) {
        formatAddLine(format);
    }
    FormatLine *line = formatAddLine(format);
    line->indent = indent;
    line->base = base;
    format->started = true;
    format->commentColumn = -1;
}

// Adds to the code of the current line, after a space if [space].
static void formatAddCode(Format *format, const char *chars, int length, bool space) {
    FormatLine *line = formatCurrent(format);
    if (space && line->codeLength > 0) {
        noxTextPut(&format->code, " ");
    }
    noxTextAppend(&format->code, chars, length);
    line->codeLength = format->code.length - line->code;
    if (memchr(chars, '\n', (size_t)length) != NULL) {
        line->multiline = true;
    }
}

// The innermost bracket open, or NULL.
static const FormatOpen *formatTop(const Format *format) {
    return format->open.count > 0 ? &format->open.values[format->open.count - 1] : NULL;
}

// The indent of a new line that starts with a piece of [type], without
// what a statement going on adds.
static int formatBase(const Format *format, TokenType type) {
    const FormatOpen *top = formatTop(format);
    return top == NULL ? 0 : noxCloses(type) ? top->indent : top->indent + 1;
}

// What a statement going on over more lines adds to the indent of the
// lines after its first: two levels, so that it stands apart from the
// block it may open (a brace on a line of its own opens one). Inside
// parens and brackets the brackets tell.
static int formatGoesOn(const Format *format, TokenType type) {
    const FormatOpen *top = formatTop(format);
    bool statements = top == NULL || top->type == TOKEN_LEFT_BRACE;
    TokenType last = format->last.type;
    bool ended = format->last.start == NULL || last == TOKEN_SEMICOLON || last == TOKEN_LEFT_BRACE ||
                 last == TOKEN_RIGHT_BRACE;
    return statements && !ended && !noxCloses(type) && type != TOKEN_LEFT_BRACE ? 2 : 0;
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
        // A field may be named by a keyword: debug.break(), event.in[0].
        if (before == TOKEN_FUN || format->beforeLast.type == TOKEN_FUN || format->beforeLast.type == TOKEN_DOT ||
            format->beforeLast.type == TOKEN_ARROW) {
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
        case TOKEN_DOT_DOT:
            return format->last.start == NULL || !endsValue(format->last.type);
        default:
            return false;
    }
}

// Writes [piece], on a new line if [newLine] (after an empty one if
// [blank]).
static void formatPiece(Format *format, const Piece *piece, bool newLine, bool blank, bool spaced) {
    bool glued = false;
    int length = (int)(piece->end - piece->start);
    if (newLine || !format->started) {
        int base = formatBase(format, piece->type);
        formatStartLine(format, blank, base + formatGoesOn(format, piece->type), base);
        formatAddCode(format, piece->start, length, false);
    } else {
        // Glued to the code before, it must not read as other tokens; nor
        // the piece before that, when those two are glued too.
        const Piece *pair[] = {&format->last, piece};
        const Piece *three[] = {&format->beforeLast, &format->last, piece};
        bool space = formatSpace(format, piece, spaced) || formatJoins(pair, 2) ||
                     (format->lastGlued && formatJoins(three, 3));
        formatAddCode(format, piece->start, length, space);
        glued = !space;
    }
    if (noxOpens(piece->type)) {
        // A block a statement opens is as deep as the statement's start.
        const FormatLine *line = formatCurrent(format);
        FormatOpen *open = ADD(format->vm, FormatOpen, format->open);
        open->type = piece->type;
        open->indent = piece->type == TOKEN_LEFT_BRACE ? line->base : line->indent;
    } else if (noxCloses(piece->type) && format->open.count > 0) {
        format->open.count--;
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
            if (format->newline == NULL) {
                format->newline = c > format->source && c[-1] == '\r' ? "\r\n" : "\n";
            }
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
        Lexer comment;
        noxInitLexer(&comment, start);
        noxSkipComment(&comment);
        c = comment.current;
        const char *end = c;
        while (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\r') {
            end--;
        }
        int length = (int)(end - start);
        int column = formatColumn(format->source, start);
        bool ends = breaks == 0 && format->started;  // A line of code.
        // It goes on with the comment at the end of the line before, below it.
        bool follows = breaks == 1 && column == format->commentColumn && formatAligns(formatCurrent(format));
        if (start[1] == '/' && (ends || follows)) {
            FormatLine *line = ends ? formatCurrent(format) : formatAddLine(format);
            line->comment = start;
            line->commentLength = length;
            line->follows = follows;
            format->commentColumn = column;
        } else if (ends) {
            formatAddCode(format, start, length, true);
            format->last.type = TOKEN_ERROR;  // Code after it gets a space.
            format->lastUnary = false;
        } else {
            // A comment on a line of its own, as deep as a statement there.
            int indent = formatBase(format, TOKEN_EOF);
            formatStartLine(format, breaks > 1, indent, indent);
            formatAddCode(format, start, length, false);
        }
        breaks = 0;
        *spaced = false;
    }
    return breaks;
}

/* Writing the result. */

// How wide the code of [line] is with its indent.
static int formatCodeWidth(const Format *format, const FormatLine *line) {
    return line->codeLength == 0 ? 0 : line->indent * FORMAT_INDENT + formatWidth(format->code.chars + line->code, line->codeLength);
}

// The lines as text, into [out].
static void formatWrite(const Format *format, TextBuffer *out) {
    int column = 0;  // Where the comments of the lines lined up start.
    for (int i = 0; i < format->lines.count; i++) {
        const FormatLine *line = &format->lines.values[i];
        if (formatAligns(line) && (i == 0 || !formatAligns(line - 1))) {
            column = 0;
            for (int j = i; j < format->lines.count && formatAligns(&format->lines.values[j]); j++) {
                int width = formatCodeWidth(format, &format->lines.values[j]);
                column = width > column ? width : column;
            }
            column += FORMAT_COMMENT_GAP;
        }
        if (line->codeLength > 0) {
            noxTextFormat(out, "%*s", line->indent * FORMAT_INDENT, "");
            noxTextAppend(out, format->code.chars + line->code, line->codeLength);
        }
        if (line->comment != NULL) {
            noxTextFormat(out, "%*s", formatAligns(line) ? column - formatCodeWidth(format, line) : FORMAT_COMMENT_GAP, "");
            noxTextAppend(out, line->comment, line->commentLength);
        }
        noxTextPut(out, format->newline);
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
        if (!noxLexPiece(&first, &x, &error) || !noxLexPiece(&second, &y, &error)) {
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
    noxTextDrop(&format->code);
    FREE_LIST(format->vm, FormatLine, format->lines);
    FREE_LIST(format->vm, FormatOpen, format->open);
}

// Pushes why there is no result.
static bool formatFail(NoxVM *vm, int line, const char *why) {
    char message[256];
    snprintf(message, sizeof(message), "line %d: %s", line, why);
    nox_push_string(vm, message);
    return false;
}

// The formatter works on the lexer's tokens, not on a syntax tree, so it
// formats any source the lexer reads, even one with a mistake the
// compiler would stop at. It keeps the lines as they were broken and
// changes only the space around the tokens:
//
// - every line is indented two spaces per bracket it is inside of, and at
//   most one more than the line that opened it; a statement that goes on
//   over more lines gets one more on the lines after the first;
// - between two tokens on a line there is one space or none, by what they
//   are (none after "(", "[" and "." or before ")", "]", "," and ";", one
//   around a binary operator, ...);
// - comments stay where they were; comments at the end of lines that
//   follow each other are lined up two spaces after the longest code;
// - at most one empty line in a row, none at the start or the end, and no
//   space at the end of a line.
//
// The tokens of the result are compared with those of the source before
// it is given back, so formatting cannot change what a script means.
bool nox_format(NoxVM *vm, const char *source) {
    Format format;
    memset(&format, 0, sizeof(format));
    format.vm = vm;
    format.source = source;
    format.code = noxTextStart(vm);
    format.commentColumn = -1;
    format.newline = NULL;
    Lexer lexer;
    noxInitLexer(&lexer, source);
    const char *end = source;
    for (;;) {
        Piece piece;
        Token error;
        if (!noxLexPiece(&lexer, &piece, &error)) {
            formatFree(&format);
            return formatFail(vm, error.line, error.chars);
        }
        bool spaced;
        int breaks = formatGap(&format, end, piece.start, &spaced);
        if (piece.type == TOKEN_EOF) {
            break;
        }
        formatPiece(&format, &piece, breaks > 0, breaks > 1, spaced);
        end = piece.end;
    }

    if (format.newline == NULL) {
        format.newline = "\n";
    }
    TextBuffer out = noxTextStart(vm);
    formatWrite(&format, &out);
    bool room = !format.code.failed && noxTextPush(&out);
    formatFree(&format);
    if (!room) {
        return formatFail(vm, 1, "Out of memory");
    }
    if (!formatSameTokens(source, nox_to_string(vm, -1, NULL))) {
        nox_pop(vm, 1);
        return formatFail(vm, 1, "the formatter would have changed the code (a bug in it)");
    }
    return true;
}
