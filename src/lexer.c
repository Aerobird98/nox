#include "lexer.h"

void noxInitLexer(Lexer *lexer, const char *source) {
    lexer->source = source;
    lexer->current = source;
    lexer->line = 1;
    lexer->parenCount = 0;
}

static bool isAlpha(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

static bool isDigit(char c) {
    return c >= '0' && c <= '9';
}

static char peek(Lexer *lexer) {
    return *lexer->current;
}

static char nextChar(Lexer *lexer) {
    lexer->current++;
    return lexer->current[-1];
}

static bool isAtEnd(Lexer *lexer) {
    return peek(lexer) == '\0';
}

static char peekNext(Lexer *lexer) {
    return isAtEnd(lexer) ? '\0' : lexer->current[1];
}

static bool matchChar(Lexer *lexer, char expected) {
    if (peek(lexer) != expected) {
        return false;
    }
    lexer->current++;
    return true;
}

static Token makeToken(Lexer *lexer, TokenType type) {
    Token token;
    token.type = type;
    token.chars = lexer->source;
    token.length = (int)(lexer->current - lexer->source);
    token.line = lexer->line;

    return token;
}

static Token errorToken(Lexer *lexer, const char *message) {
    Token token;
    token.type = TOKEN_ERROR;
    token.chars = message;
    token.length = (int)strlen(message);
    token.line = lexer->line;

    return token;
}

// The word of the language these characters are, or an identifier.
static TokenType wordType(const char *chars, int length) {
#define WORD(word, type)                                                                    \
    if (length == (int)sizeof(word) - 1 && memcmp(chars, word, sizeof(word) - 1) == 0) { \
        return type;                                                                        \
    }
    switch (chars[0]) {
        case 'a': WORD("and", TOKEN_AND) break;
        case 'b': WORD("break", TOKEN_BREAK) break;
        case 'c': WORD("class", TOKEN_CLASS) WORD("continue", TOKEN_CONTINUE) break;
        case 'd': WORD("def", TOKEN_DEF) WORD("defer", TOKEN_DEFER) break;
        case 'e': WORD("else", TOKEN_ELSE) break;
        case 'f': WORD("for", TOKEN_FOR) WORD("fun", TOKEN_FUN) WORD("false", TOKEN_FALSE) break;
        case 'i': WORD("if", TOKEN_IF) WORD("in", TOKEN_IN) WORD("is", TOKEN_IS) WORD("import", TOKEN_IMPORT) break;
        case 'm': WORD("match", TOKEN_MATCH) break;
        case 'n': WORD("nil", TOKEN_NIL) WORD("not", TOKEN_NOT) break;
        case 'o': WORD("or", TOKEN_OR) break;
        case 'r': WORD("return", TOKEN_RETURN) break;
        case 't': WORD("true", TOKEN_TRUE) WORD("try", TOKEN_TRY) break;
        case 'v': WORD("var", TOKEN_VAR) break;
        case 'y': WORD("yield", TOKEN_YIELD) break;
    }
#undef WORD
    return TOKEN_IDENTIFIER;
}

static Token identifier(Lexer *lexer) {
    while (isAlpha(peek(lexer)) || isDigit(peek(lexer))) {
        nextChar(lexer);
    }
    return makeToken(lexer, wordType(lexer->source, (int)(lexer->current - lexer->source)));
}

static bool isHexDigit(char c) {
    return isDigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

static bool isBinaryDigit(char c) {
    return c == '0' || c == '1';
}

// Consumes a run of digits. An underscore may separate two digits, as in
// 10_000, so it is only taken when a digit follows it.
static void digits(Lexer *lexer, bool (*isValid)(char c)) {
    for (;;) {
        if (isValid(peek(lexer))) {
            nextChar(lexer);
        } else if (peek(lexer) == '_' && isValid(peekNext(lexer))) {
            nextChar(lexer);
        } else {
            break;
        }
    }
}

static Token number(Lexer *lexer) {
    // Hexadecimal (0xff) and binary (0b1010) integers.
    if (lexer->source[0] == '0' && (peek(lexer) == 'x' || peek(lexer) == 'X') && isHexDigit(peekNext(lexer))) {
        nextChar(lexer);
        digits(lexer, isHexDigit);
    } else if (lexer->source[0] == '0' && (peek(lexer) == 'b' || peek(lexer) == 'B') &&
               isBinaryDigit(peekNext(lexer))) {
        nextChar(lexer);
        digits(lexer, isBinaryDigit);
    } else {
        digits(lexer, isDigit);

        // Look for a fractional part.
        if (peek(lexer) == '.' && isDigit(peekNext(lexer))) {
            // Consume the ".".
            nextChar(lexer);
            digits(lexer, isDigit);
        }

        // Look for an exponent: 1e3, 2.5E-4.
        if (peek(lexer) == 'e' || peek(lexer) == 'E') {
            char next = peekNext(lexer);

            if (isDigit(next) || ((next == '+' || next == '-') && isDigit(lexer->current[2]))) {
                nextChar(lexer);
                nextChar(lexer);
                digits(lexer, isDigit);
            }
        }
    }

    // A letter or digit glued to a number (12abc, 0b12, 0xfg) is a mistake.
    if (isAlpha(peek(lexer)) || isDigit(peek(lexer))) {
        while (isAlpha(peek(lexer)) || isDigit(peek(lexer))) {
            nextChar(lexer);
        }

        return errorToken(lexer, "Malformed number.");
    }

    return makeToken(lexer, TOKEN_NUMBER);
}

// Lexes a string from after its opening quote, or from after the right paren
// that ended an interpolated expression inside it. Stops at the closing quote
// (TOKEN_STRING) or after the next "%(" (TOKEN_INTERPOLATION), so a string
// with interpolations comes out as its pieces with the tokens of the
// expressions between them:
//
//     "a %(b + c) d"  ->  INTERPOLATION "a %(   b + c   STRING ) d"
static Token string(Lexer *lexer) {
    for (;;) {
        if (isAtEnd(lexer)) {
            return errorToken(lexer, "Unterminated string.");
        }

        char c = peek(lexer);

        if (c == '"') {
            break;
        }

        if (c == '%' && peekNext(lexer) == '(') {
            if (lexer->parenCount == NOX_MAX_INTERPOLATION_NESTING) {
                return errorToken(lexer, "Too many nested string interpolations.");
            }

            nextChar(lexer);
            nextChar(lexer);
            lexer->parens[lexer->parenCount++] = 1;
            return makeToken(lexer, TOKEN_INTERPOLATION);
        }

        if (c == '\n') {
            lexer->line++;
        } else if (c == '\\' && peekNext(lexer) != '\0') {
            // An escaped character is never a quote or an interpolation.
            nextChar(lexer);
            if (peek(lexer) == '\n') {
                lexer->line++;
            }
        }

        nextChar(lexer);
    }

    // The closing quote.
    nextChar(lexer);

    return makeToken(lexer, TOKEN_STRING);
}

// Goes past a comment in slashes and stars, which may hold others. False if
// it does not end.
static bool skipBlockComment(Lexer *lexer) {
    int open = 0;
    do {
        if (isAtEnd(lexer)) {
            return false;
        }
        char c = nextChar(lexer);
        if (c == '/' && matchChar(lexer, '*')) {
            open++;
        } else if (c == '*' && matchChar(lexer, '/')) {
            open--;
        } else if (c == '\n') {
            lexer->line++;
        }
    } while (open > 0);
    return true;
}

// A sign, or the one that has an `=` after it.
static Token orEqual(Lexer *lexer, TokenType sign, TokenType signEqual) {
    return makeToken(lexer, matchChar(lexer, '=') ? signEqual : sign);
}

Token noxLexToken(Lexer *lexer) {
    // Past blanks and comments.
    for (;;) {
        char c = peek(lexer);
        if (c == ' ' || c == '\n' || c == '\r' || c == '\t') {
            lexer->line += c == '\n';
            nextChar(lexer);
        } else if (c == '/' && peekNext(lexer) == '/') {
            while (peek(lexer) != '\n' && !isAtEnd(lexer)) {
                nextChar(lexer);
            }
        } else if (c == '/' && peekNext(lexer) == '*') {
            if (!skipBlockComment(lexer)) {
                return errorToken(lexer, "Unterminated block comment.");
            }
        } else {
            break;
        }
    }

    lexer->source = lexer->current;

    if (isAtEnd(lexer)) {
        return makeToken(lexer, TOKEN_EOF);
    }

    char c = nextChar(lexer);

    if (isAlpha(c)) {
        return identifier(lexer);
    }

    if (isDigit(c)) {
        return number(lexer);
    }

    switch (c) {
        case '(':
            if (lexer->parenCount > 0) {
                lexer->parens[lexer->parenCount - 1]++;
            }
            return makeToken(lexer, TOKEN_LEFT_PAREN);
        case ')':
            // The paren that closes an interpolation continues its string.
            if (lexer->parenCount > 0 && --lexer->parens[lexer->parenCount - 1] == 0) {
                lexer->parenCount--;
                return string(lexer);
            }
            return makeToken(lexer, TOKEN_RIGHT_PAREN);
        case '"':  return string(lexer);
        case '{':  return makeToken(lexer, TOKEN_LEFT_BRACE);
        case '}':  return makeToken(lexer, TOKEN_RIGHT_BRACE);
        case '[':  return makeToken(lexer, TOKEN_LEFT_BRACKET);
        case ']':  return makeToken(lexer, TOKEN_RIGHT_BRACKET);
        case ';':  return makeToken(lexer, TOKEN_SEMICOLON);
        case ':':  return makeToken(lexer, TOKEN_COLON);
        case ',':  return makeToken(lexer, TOKEN_COMMA);
        case '~':  return makeToken(lexer, TOKEN_TILDE);
        case '#':  return makeToken(lexer, TOKEN_HASHTAG);
        case '=':  return orEqual(lexer, TOKEN_EQUAL, TOKEN_EQUAL_EQUAL);
        case '!':  return orEqual(lexer, TOKEN_BANG, TOKEN_BANG_EQUAL);
        case '+':  return orEqual(lexer, TOKEN_PLUS, TOKEN_PLUS_EQUAL);
        case '/':  return orEqual(lexer, TOKEN_SLASH, TOKEN_SLASH_EQUAL);
        case '%':  return orEqual(lexer, TOKEN_PERCENT, TOKEN_PERCENT_EQUAL);
        case '\\': return orEqual(lexer, TOKEN_BACKSLASH, TOKEN_BACKSLASH_EQUAL);
        case '^':  return orEqual(lexer, TOKEN_CARET, TOKEN_CARET_EQUAL);
        case '-':
            return matchChar(lexer, '>') ? makeToken(lexer, TOKEN_ARROW) : orEqual(lexer, TOKEN_MINUS, TOKEN_MINUS_EQUAL);
        case '*':
            return matchChar(lexer, '*') ? orEqual(lexer, TOKEN_STAR_STAR, TOKEN_STAR_STAR_EQUAL)
                                         : orEqual(lexer, TOKEN_STAR, TOKEN_STAR_EQUAL);
        case '.':
            return matchChar(lexer, '.') ? orEqual(lexer, TOKEN_DOT_DOT, TOKEN_DOT_DOT_EQUAL) : makeToken(lexer, TOKEN_DOT);
        case '<':
            return matchChar(lexer, '<') ? orEqual(lexer, TOKEN_LESS_LESS, TOKEN_LESS_LESS_EQUAL)
                                         : orEqual(lexer, TOKEN_LESS, TOKEN_LESS_EQUAL);
        case '>':
            return matchChar(lexer, '>') ? orEqual(lexer, TOKEN_GREATER_GREATER, TOKEN_GREATER_GREATER_EQUAL)
                                         : orEqual(lexer, TOKEN_GREATER, TOKEN_GREATER_EQUAL);
        case '&':
            return matchChar(lexer, '&') ? makeToken(lexer, TOKEN_AMP_AMP) : orEqual(lexer, TOKEN_AMP, TOKEN_AMP_EQUAL);
        case '|':
            return matchChar(lexer, '|') ? makeToken(lexer, TOKEN_PIPE_PIPE) : orEqual(lexer, TOKEN_PIPE, TOKEN_PIPE_EQUAL);
        default:
            return errorToken(lexer, "Unexpected character.");
    }
}

bool noxLexPiece(Lexer *lexer, Piece *piece, Token *error) {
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
