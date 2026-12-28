#include "ahead.h"

static bool skipToBlock(Lexer *lexer, Token *token);

// How a token of a string changes the nesting of the code around it:
// `"a %(` opens an interpolation, `) b"` closes one and `) b %(` does both.
static int interpolationNesting(Token token) {
    if (token.type == TOKEN_INTERPOLATION && token.chars[0] != ')') {
        return 1;
    }
    if (token.type == TOKEN_STRING && token.chars[0] == ')') {
        return -1;
    }
    return 0;
}

// The type of [token] for the token after it: a word after a dot or an arrow
// is a name, whatever it is elsewhere.
static TokenType typePassed(Token token, TokenType before) {
    return before == TOKEN_DOT || before == TOKEN_ARROW ? TOKEN_IDENTIFIER : token.type;
}

// Whether [token], after a token of type [before], starts an expression
// with blocks of its own; [lexer] is just past it. Before the `=` of a map
// entry a keyword is a name, and an `if` after a value is the condition of a
// loop, `for foe in foes if foe.near {`.
static bool startsBlockExpression(Token token, TokenType before, Lexer lexer) {
    if (token.type != TOKEN_IF && token.type != TOKEN_MATCH && token.type != TOKEN_FOR && token.type != TOKEN_FUN) {
        return false;
    }
    switch (before) {
        case TOKEN_DOT:
        case TOKEN_ARROW:
        case TOKEN_IDENTIFIER:
        case TOKEN_NUMBER:
        case TOKEN_STRING:
        case TOKEN_TRUE:
        case TOKEN_FALSE:
        case TOKEN_NIL:
        case TOKEN_RIGHT_PAREN:
        case TOKEN_RIGHT_BRACKET:
        case TOKEN_RIGHT_BRACE:
            return false;
        default:
            return noxLexToken(&lexer).type != TOKEN_EQUAL;
    }
}

// Skips a block from its left brace [token] to the token after its right
// brace. False if the source ends first.
static bool skipBlock(Lexer *lexer, Token *token) {
    int depth = 0;
    for (;;) {
        switch (token->type) {
            case TOKEN_LEFT_BRACE:
                depth++;
                break;
            case TOKEN_RIGHT_BRACE:
                if (--depth == 0) {
                    *token = noxLexToken(lexer);
                    return true;
                }
                break;
            case TOKEN_EOF:
            case TOKEN_ERROR:
                return false;
            default:
                break;
        }
        *token = noxLexToken(lexer);
    }
}

// Skips an expression that has blocks of its own, from its first word
// [token] to the token after it: `if c { a } else { b }`, `match s { ... }
// else { ... }`, `for ... { ... }` or `fun (...) { ... }`. Their braces
// must not be taken for the block of the statement around them.
static bool skipBlockExpression(Lexer *lexer, Token *token) {
    TokenType type = token->type;
    *token = noxLexToken(lexer);
    if (!skipToBlock(lexer, token) || !skipBlock(lexer, token)) {
        return false;
    }
    if (type == TOKEN_FOR || type == TOKEN_FUN) {
        return true;
    }
    // `else` and another `if` or `match`, or the last block.
    if (token->type != TOKEN_ELSE) {
        return true;
    }
    *token = noxLexToken(lexer);
    if (token->type == TOKEN_IF || token->type == TOKEN_MATCH) {
        return skipBlockExpression(lexer, token);
    }
    return skipBlock(lexer, token);
}

// Skips the tokens up to the left brace that opens a block, outside any
// parentheses or brackets and any expression with blocks of its own: the
// end of a condition or a match subject. False if the source ends first.
static bool skipToBlock(Lexer *lexer, Token *token) {
    int depth = 0;
    TokenType before = TOKEN_EOF;
    for (;;) {
        if (startsBlockExpression(*token, before, *lexer)) {
            if (!skipBlockExpression(lexer, token)) {
                return false;
            }
            before = TOKEN_RIGHT_BRACE;
            continue;
        }
        before = typePassed(*token, before);
        depth += interpolationNesting(*token);
        switch (token->type) {
            case TOKEN_LEFT_PAREN:
            case TOKEN_LEFT_BRACKET:
                depth++;
                break;
            case TOKEN_RIGHT_PAREN:
            case TOKEN_RIGHT_BRACKET:
                depth--;
                break;
            case TOKEN_LEFT_BRACE:
                if (depth <= 0) {
                    return true;
                }
                break;
            case TOKEN_EOF:
            case TOKEN_ERROR:
            case TOKEN_SEMICOLON:
                return false;
            default:
                break;
        }
        *token = noxLexToken(lexer);
    }
}

Skim noxSkimFrom(Lexer lexer, Token token, TokenType before) {
    Skim ahead;
    ahead.lexer = lexer;
    ahead.token = token;
    ahead.before = before;
    ahead.depth = 0;
    return ahead;
}

bool noxSkim(Skim *ahead) {
    while (startsBlockExpression(ahead->token, ahead->before, ahead->lexer)) {
        if (!skipBlockExpression(&ahead->lexer, &ahead->token)) {
            return false;
        }
        ahead->before = TOKEN_RIGHT_BRACE;
    }
    ahead->depth += interpolationNesting(ahead->token);
    switch (ahead->token.type) {
        case TOKEN_LEFT_PAREN:
        case TOKEN_LEFT_BRACKET:
        case TOKEN_LEFT_BRACE:
            ahead->depth++;
            return true;
        case TOKEN_RIGHT_PAREN:
        case TOKEN_RIGHT_BRACKET:
        case TOKEN_RIGHT_BRACE:
            return --ahead->depth >= 0;
        case TOKEN_SEMICOLON:
            return ahead->depth > 0;
        case TOKEN_ERROR:
        case TOKEN_EOF:
            return false;
        default:
            return true;
    }
}

void noxSkimOn(Skim *ahead) {
    ahead->before = typePassed(ahead->token, ahead->before);
    ahead->token = noxLexToken(&ahead->lexer);
}

bool noxSkimAt(Skim *ahead, TokenType type) { return ahead->depth == 0 && ahead->token.type == type; }

int noxArgumentsAhead(Token open, Lexer lexer, int *defaults) {
    if (defaults != NULL) {
        *defaults = 0;
    }
    if (open.type != TOKEN_LEFT_PAREN) {
        return -1;
    }
    int count = 0;
    Skim ahead = noxSkimFrom(lexer, open, open.type);
    noxSkimOn(&ahead);
    for (; noxSkim(&ahead); noxSkimOn(&ahead)) {
        if (noxSkimAt(&ahead, TOKEN_DOT_DOT) && (ahead.before == TOKEN_LEFT_PAREN || ahead.before == TOKEN_COMMA)) {
            return -1;  // As many as a list has: `f(..list)`.
        }
        if (noxSkimAt(&ahead, TOKEN_COMMA)) {
            count++;
        } else if (noxSkimAt(&ahead, TOKEN_EQUAL) && defaults != NULL) {
            (*defaults)++;
        }
    }
    if (ahead.depth >= 0) {
        return -1;
    }
    // (A trailing comma has no argument after it, and `()` none at all.)
    return ahead.before == TOKEN_COMMA || ahead.before == TOKEN_LEFT_PAREN ? count : count + 1;
}

bool noxElseAhead(Lexer lexer) {
    Token token;
    do {
        token = noxLexToken(&lexer);
        if (!skipToBlock(&lexer, &token) || !skipBlock(&lexer, &token) || token.type != TOKEN_ELSE) {
            return false;
        }
        token = noxLexToken(&lexer);
    } while (token.type == TOKEN_IF || token.type == TOKEN_MATCH);
    return true;
}

bool noxGoesThrough(Lexer lexer, Token token) {
    TokenType type = token.type;
    if (type == TOKEN_IDENTIFIER) {
        type = noxLexToken(&lexer).type;
        return type == TOKEN_IN || type == TOKEN_COMMA;
    }
    if (type != TOKEN_LEFT_BRACKET) {
        return false;
    }
    do {
        if (noxLexToken(&lexer).type != TOKEN_IDENTIFIER) {
            return false;
        }
        type = noxLexToken(&lexer).type;
    } while (type == TOKEN_COMMA);
    return type == TOKEN_RIGHT_BRACKET && noxLexToken(&lexer).type == TOKEN_IN;
}

bool noxBranchesHoldValues(Lexer lexer, Token token) {
    TokenType word = token.type;
    token = noxLexToken(&lexer);
    if ((word == TOKEN_FOR && !noxGoesThrough(lexer, token)) || !skipToBlock(&lexer, &token)) {
        return false;
    }
    if (word == TOKEN_MATCH) {
        // Past the brace of the match, up to the block of its first case.
        token = noxLexToken(&lexer);
        if (token.type == TOKEN_RIGHT_BRACE || !skipToBlock(&lexer, &token)) {
            return false;
        }
    }

    // [token] is the left brace of the first block.
    token = noxLexToken(&lexer);
    switch (token.type) {
        case TOKEN_RIGHT_BRACE:
        case TOKEN_LEFT_BRACE:
        case TOKEN_VAR:
        case TOKEN_DEF:
        case TOKEN_TRY:
        case TOKEN_DEFER:
        case TOKEN_CLASS:
        case TOKEN_RETURN:
        case TOKEN_BREAK:
        case TOKEN_CONTINUE:
        case TOKEN_IMPORT:
            return false;
        case TOKEN_IF:
        case TOKEN_MATCH:
        case TOKEN_FOR:
            return noxBranchesHoldValues(lexer, token);
        case TOKEN_FUN: {
            // `fun name(` declares; `fun (` starts a value, or a statement
            // that does something with one: the semicolon tells.
            Lexer after = lexer;
            if (noxLexToken(&after).type == TOKEN_IDENTIFIER) {
                return false;
            }
            break;
        }
        default:
            break;
    }

    // A statement assigns or ends with a semicolon; a value has neither
    // outside of brackets of its own.
    Skim ahead = noxSkimFrom(lexer, token, TOKEN_LEFT_BRACE);
    while (noxSkim(&ahead)) {
        if (ahead.depth == 0 && noxAssigns(ahead.token.type)) {
            return false;
        }
        noxSkimOn(&ahead);
    }
    return ahead.depth < 0 && ahead.token.type == TOKEN_RIGHT_BRACE;
}
