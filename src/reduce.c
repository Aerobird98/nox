/* nox_reduce: the smallest source that still fails the same way.

   Delta debugging in the spirit of ddmin, on two kinds of piece in turn:
   whole lines first, then the lexer's tokens (a string with its
   interpolations is one). For each kind, chunks of half the pieces, then a
   quarter, and so on down to one piece at a time are taken out, and a
   chunk stays out when the host's test says the source without it still
   fails as before; then windows of a few pieces at every piece, and pairs
   of brackets around what they hold. The two kinds take turns until
   neither takes anything more out. A token goes with the space and comments before it, so what is
   left keeps the source's own spacing.
*/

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
    ReduceSpan *spans;
    int count;
    int capacity;
    char *text;  // The source made of the spans that are in.
    size_t textCapacity;
} Reducer;

static void reduceAddSpan(Reducer *reducer, const char *start, const char *end) {
    if (reducer->count == reducer->capacity) {
        int capacity = reducer->capacity < 64 ? 64 : reducer->capacity * 2;
        reducer->spans = (ReduceSpan *)noxRawReallocate(reducer->vm, reducer->spans, sizeof(ReduceSpan) * (size_t)capacity);
        reducer->capacity = capacity;
    }
    reducer->spans[reducer->count++] = (ReduceSpan){start, end, true, false};
}

// The source of the spans that are in, into reducer->text.
static const char *reduceJoin(Reducer *reducer) {
    size_t length = 0;
    for (int i = 0; i < reducer->count; i++) {
        if (reducer->spans[i].in) {
            length += (size_t)(reducer->spans[i].end - reducer->spans[i].start);
        }
    }
    if (reducer->text == NULL || length + 1 > reducer->textCapacity) {
        reducer->text = (char *)noxRawReallocate(reducer->vm, reducer->text, length + 1);
        reducer->textCapacity = length + 1;
    }
    char *out = reducer->text;
    for (int i = 0; i < reducer->count; i++) {
        if (reducer->spans[i].in) {
            size_t size = (size_t)(reducer->spans[i].end - reducer->spans[i].start);
            memcpy(out, reducer->spans[i].start, size);
            out += size;
        }
    }
    *out = '\0';
    return reducer->text;
}

// Splits [source] into lines (each with its line end) or into tokens
// (each with the space before it, the rest of the source a last piece).
static bool reduceSplit(Reducer *reducer, const char *source, bool tokens) {
    reducer->count = 0;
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
    int inside = 0;
    for (*last = first; *last < pieces && inside < size; (*last)++) {
        inside += reducer->spans[*last].in;
    }
    if (inside < size) {
        return false;
    }
    for (int i = first; i < *last; i++) {
        reducer->spans[i].out = reducer->spans[i].in;  // Taken out now.
        reducer->spans[i].in = false;
    }
    if (reducer->fails(reduceJoin(reducer), reducer->data)) {
        return true;
    }
    for (int i = first; i < *last; i++) {
        reducer->spans[i].in = reducer->spans[i].out;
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
    bool took = false;
    for (int open = 0; open < pieces; open++) {
        if (!reducer->spans[open].in || reduceBracketOf(&reducer->spans[open]) != 1) {
            continue;
        }
        int depth = 0, close = open;
        for (; close < pieces; close++) {
            if (reducer->spans[close].in && (depth += reduceBracketOf(&reducer->spans[close])) == 0) {
                break;
            }
        }
        if (close == pieces) {
            continue;
        }
        reducer->spans[open].in = reducer->spans[close].in = false;
        if (reducer->fails(reduceJoin(reducer), reducer->data)) {
            took = true;
        } else {
            reducer->spans[open].in = reducer->spans[close].in = true;
        }
    }
    return took;
}

// Windows of up to this many pieces are also tried at every piece, which
// the halving's chunks miss: a call's name with its bracket, a key with
// its value.
#define REDUCE_WINDOW 4

// Takes out what it can of the pieces of [source]; true if it took any.
// The reduced source is then in reducer->text.
static bool reducePass(Reducer *reducer, const char *source, bool tokens) {
    if (!reduceSplit(reducer, source, tokens)) {
        return false;
    }
    int pieces = tokens ? reducer->count - 1 : reducer->count;  // Not the rest after the last token.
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
            if (reducer->spans[first].in) {
                took |= reduceTryOut(reducer, first, pieces, size, &last);
            }
        }
    }
    if (tokens) {
        took |= reduceUnwrap(reducer, pieces);
    }
    reduceJoin(reducer);
    return took;
}

bool nox_reduce(NoxVM *vm, const char *source, NoxReduceFn fails, void *data) {
    if (!fails(source, data)) {
        return false;
    }
    Reducer reducer;
    memset(&reducer, 0, sizeof(reducer));
    reducer.vm = vm;
    reducer.fails = fails;
    reducer.data = data;

    // The source being reduced, a copy the pieces point into.
    size_t length = strlen(source);
    char *current = (char *)noxRawReallocate(vm, NULL, length + 1);
    memcpy(current, source, length + 1);
    for (bool tokens = false, idle = false;; tokens = !tokens) {
        bool took = reducePass(&reducer, current, tokens);
        if (took) {
            length = strlen(reducer.text);
            current = (char *)noxRawReallocate(vm, current, length + 1);
            memcpy(current, reducer.text, length + 1);
        } else if (idle) {
            break;  // Neither lines nor tokens.
        }
        idle = !took;
    }
    nox_push_lstring(vm, current, length);
    noxRawReallocate(vm, current, 0);
    noxRawReallocate(vm, reducer.text, 0);
    noxRawReallocate(vm, reducer.spans, 0);
    return true;
}
