/* nox_reduce: the smallest source that still fails the same way. */

#include <string.h>

#include "lexer.h"
#include "memory.h"
#include "vm.h"

// A piece of the source: [start, end), and whether it is still in.
typedef struct {
    const char *start;
    const char *end;
    bool in;
    bool out;  // Taken out by the try being made.
} ReduceSpan;

typedef struct {
    VM *vm;
    NoxReduceFn fails;
    void *data;
    char *source;  // What is being reduced,
    LIST(ReduceSpan) spans;  // its pieces,
    char *text;    // and what those that are in make (reduceJoin).
} Reducer;

static void reduceAddSpan(Reducer *reducer, const char *start, const char *end) {
    ReduceSpan *span = ADD(reducer->vm, ReduceSpan, reducer->spans);
    span->start = start;
    span->end = end;
    span->in = true;
}

// Puts the pieces that are in together.
static void reduceJoin(Reducer *reducer) {
    char *out = reducer->text;
    for (int i = 0; i < reducer->spans.count; i++) {
        const ReduceSpan *span = &reducer->spans.values[i];
        if (span->in) {
            memcpy(out, span->start, (size_t)(span->end - span->start));
            out += span->end - span->start;
        }
    }
    *out = '\0';
}

// Whether what is in still fails as before.
static bool reduceFails(Reducer *reducer) {
    reduceJoin(reducer);
    return reducer->fails(reducer->text, reducer->data);
}

// Splits the source into lines (each with its line end) or into tokens
// (each with the space before it, the rest of the source a last piece).
static bool reduceSplit(Reducer *reducer, bool tokens) {
    const char *source = reducer->source;
    reducer->spans.count = 0;
    if (!tokens) {
        for (const char *start = source; *start != '\0';) {
            const char *end = strchr(start, '\n');
            end = end != NULL ? end + 1 : start + strlen(start);
            reduceAddSpan(reducer, start, end);
            start = end;
        }
        return true;
    }
    Lexer lexer;
    noxInitLexer(&lexer, source);
    const char *end = source;
    for (;;) {
        Piece piece;
        Token error;
        if (!noxLexPiece(&lexer, &piece, &error)) {
            return false;
        }
        if (piece.type == TOKEN_EOF) {
            break;
        }
        if (piece.end > end) {  // Not an empty piece (one the lexer makes up).
            reduceAddSpan(reducer, end, piece.end);
            end = piece.end;
        }
    }
    reduceAddSpan(reducer, end, end + strlen(end));
    return true;
}

// Takes the next [size] pieces still in from [first] out if the source
// still fails without them; [*last] is where they end. True if it took
// them, false also when none is left.
static bool reduceTryOut(Reducer *reducer, int first, int pieces, int size, int *last) {
    ReduceSpan *spans = reducer->spans.values;
    int inside = 0;
    for (*last = first; *last < pieces && inside < size; (*last)++) {
        inside += spans[*last].in;
    }
    if (inside < size) {
        return false;
    }
    for (int i = first; i < *last; i++) {
        spans[i].out = spans[i].in;  // Taken out now.
        spans[i].in = false;
    }
    if (reduceFails(reducer)) {
        return true;
    }
    for (int i = first; i < *last; i++) {
        spans[i].in = spans[i].out;
    }
    return false;
}

// The bracket a token piece ends with: 1 opening, -1 closing, 0 none.
static int reduceBracketOf(const ReduceSpan *span) {
    char last = span->end[-1];
    return last == '(' || last == '[' || last == '{' ? 1 : last == ')' || last == ']' || last == '}' ? -1 : 0;
}

// Takes a pair of brackets out, keeping what is between them, wherever the
// source still fails without them: (nobody) is nobody.
static bool reduceUnwrap(Reducer *reducer, int pieces) {
    ReduceSpan *spans = reducer->spans.values;
    bool took = false;
    for (int open = 0; open < pieces; open++) {
        if (!spans[open].in || reduceBracketOf(&spans[open]) != 1) {
            continue;
        }
        int depth = 0, close = open;
        for (; close < pieces; close++) {
            if (spans[close].in && (depth += reduceBracketOf(&spans[close])) == 0) {
                break;
            }
        }
        if (close == pieces) {
            continue;
        }
        spans[open].in = spans[close].in = false;
        if (reduceFails(reducer)) {
            took = true;
        } else {
            spans[open].in = spans[close].in = true;
        }
    }
    return took;
}

// Windows of up to this many pieces are also tried at every piece, which
// the halving's chunks miss: a call's name with its bracket, a key with
// its value.
#define REDUCE_WINDOW 4

// Takes out what it can of the pieces of the source; true if it took any.
static bool reducePass(Reducer *reducer, bool tokens) {
    if (!reduceSplit(reducer, tokens)) {
        return false;
    }
    int pieces = tokens ? reducer->spans.count - 1 : reducer->spans.count;  // Not the rest after the last token.
    bool took = false;
    int last;
    for (int size = pieces / 2 > 0 ? pieces / 2 : 1;; size = size / 2 > 0 ? size / 2 : 1) {
        bool tookNow = false;
        for (int first = 0; first < pieces; first = last) {
            tookNow |= reduceTryOut(reducer, first, pieces, size, &last);
            if (last == first) {
                break;
            }
        }
        took |= tookNow;
        if (size == 1 && !tookNow) {
            break;
        }
    }
    for (int size = REDUCE_WINDOW; size >= 2; size--) {
        for (int first = 0; first < pieces; first++) {
            if (reducer->spans.values[first].in) {
                took |= reduceTryOut(reducer, first, pieces, size, &last);
            }
        }
    }
    if (tokens) {
        took |= reduceUnwrap(reducer, pieces);
    }
    // What is left is the source from now on.
    reduceJoin(reducer);
    char *left = reducer->text;
    reducer->text = reducer->source;
    reducer->source = left;
    return took;
}

// Delta debugging in the spirit of ddmin, on two kinds of piece in turn:
// whole lines first, then the lexer's tokens (a string with its
// interpolations is one). For each kind, chunks of half the pieces, then a
// quarter, and so on down to one piece at a time are taken out, and a
// chunk stays out when the host's test says the source without it still
// fails as before; then windows of a few pieces at every piece, and pairs
// of brackets around what they hold. The two kinds take turns until
// neither takes anything more out. A token goes with the space and comments
// before it, so what is left keeps the source's own spacing.
bool nox_reduce(NoxVM *vm, const char *source, NoxReduceFn fails, void *data) {
    if (!fails(source, data)) {
        return false;
    }
    Reducer reducer;
    memset(&reducer, 0, sizeof(reducer));
    reducer.vm = vm;
    reducer.fails = fails;
    reducer.data = data;
    size_t size = strlen(source) + 1;
    reducer.source = (char *)noxRawReallocate(vm, NULL, size);
    reducer.text = (char *)noxRawReallocate(vm, NULL, size);
    memcpy(reducer.source, source, size);

    // Lines and tokens, until neither takes anything out.
    bool tokens = false;
    for (int idle = 0; idle < 2; tokens = !tokens) {
        idle = reducePass(&reducer, tokens) ? 0 : idle + 1;
    }
    nox_push_string(vm, reducer.source);
    noxRawReallocate(vm, reducer.source, 0);
    noxRawReallocate(vm, reducer.text, 0);
    FREE_LIST(vm, ReduceSpan, reducer.spans);
    return true;
}
