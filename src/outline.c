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

// A bracket still open, or, before any, the script.
typedef struct {
    TokenType type;
    int symbol;     // The declaration in whose body it is, or -1.
    bool declares;  // The script or the body of a class: its declarations are told.
} OutlineOpen;

typedef struct {
    VM *vm;
    const char *source;
    LIST(NoxSymbol) symbols;
    LIST(OutlineOpen) open;
} Outline;

static int outlineOffset(const Outline *outline, const Piece *piece) {
    return (int)(piece->start - outline->source);
}

static void outlineEnter(Outline *outline, TokenType type, int symbol, bool declares) {
    OutlineOpen *open = ADD(outline->vm, OutlineOpen, outline->open);
    open->type = type;
    open->symbol = symbol;
    open->declares = declares;
}

// The innermost bracket open.
static const OutlineOpen *outlineTop(const Outline *outline) {
    return &outline->open.values[outline->open.count - 1];
}

// Adds a declaration; returns its index.
static int outlineAdd(Outline *outline, NoxSymbolKind kind, const Piece *keyword, const Piece *name) {
    NoxSymbol *symbol = ADD(outline->vm, NoxSymbol, outline->symbols);
    symbol->kind = kind;
    symbol->offset = outlineOffset(outline, name);
    symbol->length = (int)(name->end - name->start);
    symbol->start = outlineOffset(outline, keyword);
    symbol->end = symbol->offset + symbol->length;  // Until its end is found.
    symbol->parent = outlineTop(outline)->symbol;
    return outline->symbols.count - 1;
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
    outlineEnter(&outline, TOKEN_EOF, -1, true);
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
        const OutlineOpen *top = outlineTop(&outline);
        int depth = outline.open.count;
        bool members = top->declares && depth > 1;  // A class's, not the script's.

        if (wait == WAIT_NAME) {
            wait = WAIT_NOTHING;
            bool isClass = keyword.type == TOKEN_CLASS;
            // A fun at the top level without a name is a function value, and
            // one in a class before a `=` the name of a field.
            if (piece.type == TOKEN_IDENTIFIER || (members && !isClass && piece.type != TOKEN_LEFT_PAREN && piece.type != TOKEN_EQUAL)) {
                NoxSymbolKind kind = isClass ? NOX_SYMBOL_CLASS : members ? NOX_SYMBOL_METHOD : NOX_SYMBOL_FUNCTION;
                first = outlineAdd(&outline, kind, &keyword, &piece);
                wait = WAIT_BODY;
                continue;
            }
        } else if (wait == WAIT_NAMES && depth == waitDepth) {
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

        if (wait == WAIT_END && depth == waitDepth && piece.type == TOKEN_SEMICOLON) {
            for (int i = first; i >= 0 && i < outline.symbols.count; i++) {
                outline.symbols.values[i].end = outlineOffset(&outline, &piece) + 1;
            }
            wait = WAIT_NOTHING;
            continue;
        }

        switch (piece.type) {
            case TOKEN_LEFT_BRACE:
            case TOKEN_LEFT_PAREN:
            case TOKEN_LEFT_BRACKET: {
                bool body = wait == WAIT_BODY && piece.type == TOKEN_LEFT_BRACE && depth == waitDepth;
                outlineEnter(&outline, piece.type, body ? first : top->symbol, body && keyword.type == TOKEN_CLASS);
                if (body) {
                    wait = WAIT_NOTHING;
                }
                break;
            }
            case TOKEN_RIGHT_BRACE:
            case TOKEN_RIGHT_PAREN:
            case TOKEN_RIGHT_BRACKET: {
                if (depth > 1) {
                    outline.open.count--;
                    if (top->type == TOKEN_LEFT_BRACE && top[-1].symbol != top->symbol) {
                        outline.symbols.values[top->symbol].end = outlineOffset(&outline, &piece) + 1;
                    }
                }
                break;
            }
            case TOKEN_SEMICOLON:
                if (wait == WAIT_BODY && depth == waitDepth) {
                    wait = WAIT_NOTHING;  // A declaration without a body.
                }
                break;
            case TOKEN_FUN:
            case TOKEN_CLASS:
                if (top->declares && wait == WAIT_NOTHING) {
                    keyword = piece;
                    wait = WAIT_NAME;
                    waitDepth = depth;
                }
                break;
            case TOKEN_VAR:
            case TOKEN_DEF:
                if (top->declares && wait == WAIT_NOTHING) {
                    keyword = piece;
                    wait = WAIT_NAMES;
                    waitDepth = depth;
                    first = -1;
                }
                break;
            case TOKEN_IDENTIFIER:
                // `inherited = value;`
                if (members && wait == WAIT_NOTHING) {
                    first = outlineAdd(&outline, NOX_SYMBOL_FIELD, &piece, &piece);
                    wait = WAIT_END;
                    waitDepth = depth;
                }
                break;
            default:
                break;
        }
    }

    for (int i = 0; i < outline.symbols.count; i++) {
        fn(vm, &outline.symbols.values[i], i, data);
    }
    FREE_LIST(vm, NoxSymbol, outline.symbols);
    FREE_LIST(vm, OutlineOpen, outline.open);
    return ok;
}

bool nox_brackets(NoxVM *vm, const char *source, NoxBracketFn fn, void *data) {
    Lexer lexer;
    noxInitLexer(&lexer, source);
    LIST(Piece) open = {0, 0, NULL};  // The brackets still open.
    bool ok;
    Piece piece;
    Token error;
    while ((ok = noxLexPiece(&lexer, &piece, &error)) && piece.type != TOKEN_EOF) {
        if (noxOpens(piece.type)) {
            *ADD(vm, Piece, open) = piece;
        } else if (noxCloses(piece.type)) {
            // It closes the nearest open one of its kind (the token before
            // it); those opened after that were never closed (the script has
            // a mistake).
            int at = open.count - 1;
            while (at >= 0 && open.values[at].type != piece.type - 1) {
                at--;
            }
            if (at >= 0) {
                open.count = at;
                fn(vm, (int)(open.values[at].start - source), (int)(piece.start - source), data);
            }
        }
    }
    FREE_LIST(vm, Piece, open);
    return ok;
}
