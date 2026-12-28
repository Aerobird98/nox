/* The outline of a script (nox_outline): its declarations at the top level
   and in its classes, for an editor's outline and its "go to symbol"; and
   its pairs of brackets (nox_brackets), for folding. Both read the pieces
   of the lexer (noxLexPiece), as the formatter does, so a script the
   compiler would stop at has them too.
*/

#include <string.h>

#include "lexer.h"
#include "memory.h"
#include "vm.h"

// What a bracket still open is: the body of a declaration, a class's body,
// or anything else.
typedef struct {
    TokenType type;
    int symbol;  // The declaration whose body it is, or -1.
    bool members;  // A class's body: its declarations are told.
} OutlineOpen;

typedef struct {
    VM *vm;
    const char *source;
    NoxSymbol *symbols;
    int count, capacity;
    OutlineOpen *open;
    int depth, openCapacity;
} Outline;

static void *outlineGrow(Outline *outline, void *items, int *capacity, size_t size) {
    *capacity = *capacity < 16 ? 16 : *capacity * 2;
    return noxRawReallocate(outline->vm, items, size * (size_t)*capacity);
}

static int outlineOffset(const Outline *outline, const Piece *piece) {
    return (int)(piece->start - outline->source);
}

static int outlineAdd(Outline *outline, NoxSymbolKind kind, const Piece *keyword, const Piece *name) {
    if (outline->count == outline->capacity) {
        outline->symbols = (NoxSymbol *)outlineGrow(outline, outline->symbols, &outline->capacity, sizeof(NoxSymbol));
        if (outline->symbols == NULL) {
            outline->count = outline->capacity = 0;
            return -1;
        }
    }
    const OutlineOpen *top = outline->depth > 0 ? &outline->open[outline->depth - 1] : NULL;
    NoxSymbol *symbol = &outline->symbols[outline->count];
    symbol->kind = kind;
    symbol->offset = outlineOffset(outline, name);
    symbol->length = (int)(name->end - name->start);
    symbol->start = outlineOffset(outline, keyword);
    symbol->end = symbol->offset + symbol->length;  // Until its end is found.
    symbol->parent = top != NULL ? top->symbol : -1;
    return outline->count++;
}

static void outlinePush(Outline *outline, TokenType type, int symbol, bool members) {
    if (outline->depth == outline->openCapacity) {
        outline->open = (OutlineOpen *)outlineGrow(outline, outline->open, &outline->openCapacity, sizeof(OutlineOpen));
        if (outline->open == NULL) {
            outline->depth = outline->openCapacity = 0;
            return;
        }
    }
    outline->open[outline->depth++] = (OutlineOpen){type, symbol, members};
}

// What a declaration being read waits for.
typedef enum {
    WAIT_NOTHING,
    WAIT_NAME,   // The name after fun or class.
    WAIT_BODY,   // The brace of its body, after the parameters.
    WAIT_NAMES,  // More names of var or def, until = or ;.
    WAIT_END     // The semicolon of var or def.
} OutlineWait;

bool nox_outline(NoxVM *vm, const char *source, NoxSymbolFn fn, void *data) {
    Outline outline;
    memset(&outline, 0, sizeof(outline));
    outline.vm = vm;
    outline.source = source;
    Lexer lexer;
    noxInitLexer(&lexer, source);

    OutlineWait wait = WAIT_NOTHING;
    Piece keyword = {TOKEN_EOF, source, source, 1};
    int first = -1;      // The first symbol of the declaration being read.
    int waitDepth = 0;   // The depth it was started at.
    bool ok = true;
    for (;;) {
        Piece piece;
        Token error;
        if (!noxLexPiece(&lexer, &piece, &error)) {
            ok = false;
            break;
        }
        if (piece.type == TOKEN_EOF) {
            break;
        }
        const OutlineOpen *top = outline.depth > 0 ? &outline.open[outline.depth - 1] : NULL;
        bool declarations = top == NULL || top->members;  // Where declarations are told.
        bool members = top != NULL && top->members;

        if (wait == WAIT_NAME) {
            wait = WAIT_NOTHING;
            bool isClass = keyword.type == TOKEN_CLASS;
            // A fun at the top level without a name is a function value.
            if (piece.type == TOKEN_IDENTIFIER || (members && !isClass && piece.type != TOKEN_LEFT_PAREN)) {
                NoxSymbolKind kind = isClass ? NOX_SYMBOL_CLASS : members ? NOX_SYMBOL_METHOD : NOX_SYMBOL_FUNCTION;
                first = outlineAdd(&outline, kind, &keyword, &piece);
                wait = WAIT_BODY;
                continue;
            }
        } else if (wait == WAIT_NAMES && outline.depth == waitDepth) {
            if (piece.type == TOKEN_IDENTIFIER) {
                NoxSymbolKind kind = members ? NOX_SYMBOL_FIELD : keyword.type == TOKEN_DEF ? NOX_SYMBOL_CONSTANT : NOX_SYMBOL_VARIABLE;
                int index = outlineAdd(&outline, kind, &keyword, &piece);
                first = first < 0 ? index : first;
                continue;
            }
            if (piece.type == TOKEN_LEFT_BRACKET || piece.type == TOKEN_RIGHT_BRACKET) {
                continue;  // `var [x, y] = list;`
            }
            if (piece.type != TOKEN_COMMA) {
                wait = WAIT_END;
            }
        }

        if (wait == WAIT_END && outline.depth == waitDepth && piece.type == TOKEN_SEMICOLON) {
            for (int i = first; i >= 0 && i < outline.count; i++) {
                outline.symbols[i].end = outlineOffset(&outline, &piece) + 1;
            }
            wait = WAIT_NOTHING;
            continue;
        }

        switch (piece.type) {
            case TOKEN_LEFT_BRACE:
            case TOKEN_LEFT_PAREN:
            case TOKEN_LEFT_BRACKET: {
                bool body = wait == WAIT_BODY && piece.type == TOKEN_LEFT_BRACE && outline.depth == waitDepth;
                bool classBody = body && keyword.type == TOKEN_CLASS;
                outlinePush(&outline, piece.type, body ? first : top != NULL ? top->symbol : -1, classBody);
                if (body) {
                    wait = WAIT_NOTHING;
                }
                break;
            }
            case TOKEN_RIGHT_BRACE:
            case TOKEN_RIGHT_PAREN:
            case TOKEN_RIGHT_BRACKET: {
                if (outline.depth > 0) {
                    OutlineOpen *closed = &outline.open[--outline.depth];
                    bool ends = closed->type == TOKEN_LEFT_BRACE && closed->symbol >= 0 &&
                                (outline.depth == 0 || outline.open[outline.depth - 1].symbol != closed->symbol);
                    if (ends) {
                        outline.symbols[closed->symbol].end = outlineOffset(&outline, &piece) + 1;
                    }
                }
                break;
            }
            case TOKEN_SEMICOLON:
                if (wait == WAIT_BODY && outline.depth == waitDepth) {
                    wait = WAIT_NOTHING;  // A declaration without a body.
                }
                break;
            case TOKEN_FUN:
            case TOKEN_CLASS:
                if (declarations && wait == WAIT_NOTHING) {
                    keyword = piece;
                    wait = WAIT_NAME;
                    waitDepth = outline.depth;
                }
                break;
            case TOKEN_VAR:
            case TOKEN_DEF:
                if (declarations && wait == WAIT_NOTHING) {
                    keyword = piece;
                    wait = WAIT_NAMES;
                    waitDepth = outline.depth;
                    first = -1;
                }
                break;
            default:
                break;
        }
    }

    for (int i = 0; i < outline.count; i++) {
        fn(vm, &outline.symbols[i], i, data);
    }
    noxRawReallocate(vm, outline.symbols, 0);
    noxRawReallocate(vm, outline.open, 0);
    return ok;
}

bool nox_brackets(NoxVM *vm, const char *source, NoxBracketFn fn, void *data) {
    Lexer lexer;
    noxInitLexer(&lexer, source);
    int *open = NULL;  // The bytes of the brackets still open.
    int depth = 0;
    int capacity = 0;
    bool ok = true;
    for (;;) {
        Piece piece;
        Token error;
        if (!noxLexPiece(&lexer, &piece, &error)) {
            ok = false;
            break;
        }
        int offset = (int)(piece.start - source);
        if (piece.type == TOKEN_EOF) {
            break;
        } else if (piece.type == TOKEN_LEFT_BRACE || piece.type == TOKEN_LEFT_BRACKET || piece.type == TOKEN_LEFT_PAREN) {
            if (depth == capacity) {
                int grown = capacity < 16 ? 16 : capacity * 2;
                int *more = (int *)noxRawReallocate(vm, open, sizeof(int) * (size_t)grown);
                if (more == NULL) {
                    ok = false;
                    break;
                }
                open = more;
                capacity = grown;
            }
            open[depth++] = offset;
        } else if ((piece.type == TOKEN_RIGHT_BRACE || piece.type == TOKEN_RIGHT_BRACKET || piece.type == TOKEN_RIGHT_PAREN) &&
                   depth > 0) {
            // A closing bracket closes the nearest open one of its kind; those
            // opened after it were never closed (the script has a mistake).
            char opening = source[offset] == '}' ? '{' : source[offset] == ']' ? '[' : '(';
            int at = depth - 1;
            while (at >= 0 && source[open[at]] != opening) at--;
            if (at >= 0) {
                depth = at;
                fn(vm, open[depth], offset, data);
            }
        }
    }
    noxRawReallocate(vm, open, 0);
    return ok;
}
