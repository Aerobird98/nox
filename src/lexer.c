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
    if (isAtEnd(lexer)) {
        return '\0';
    }

    return lexer->current[1];
}

static bool matchChar(Lexer *lexer, char expected) {
    if (isAtEnd(lexer)) {
        return false;
    }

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

static TokenType checkKeyword(Lexer *lexer, int index, int length, const char *rest, TokenType type) {
    if (lexer->current - lexer->source == index + length && memcmp(lexer->source + index, rest, length) == 0) {
        return type;
    }

    return TOKEN_IDENTIFIER;
}

static TokenType identifierType(Lexer *lexer) {
    switch (lexer->source[0]) {
        case 'a': {
            return checkKeyword(lexer, 1, 2, "nd", TOKEN_AND);
        }
        case 'b': {
            return checkKeyword(lexer, 1, 4, "reak", TOKEN_BREAK);
        }
        case 'c': {
            if (lexer->current - lexer->source > 1 && lexer->source[1] == 'l') {
                return checkKeyword(lexer, 2, 3, "ass", TOKEN_CLASS);
            }
            return checkKeyword(lexer, 1, 7, "ontinue", TOKEN_CONTINUE);
        }
        case 'm': {
            return checkKeyword(lexer, 1, 4, "atch", TOKEN_MATCH);
        }
        case 'd': {
            if (lexer->current - lexer->source == 5) {
                return checkKeyword(lexer, 1, 4, "efer", TOKEN_DEFER);
            }
            return checkKeyword(lexer, 1, 2, "ef", TOKEN_DEF);
        }
        case 'e': {
            return checkKeyword(lexer, 1, 3, "lse", TOKEN_ELSE);
        }
        case 'f': {
            if (lexer->current - lexer->source > 1) {
                switch (lexer->source[1]) {
                    case 'a': {
                        return checkKeyword(lexer, 2, 3, "lse", TOKEN_FALSE);
                    }
                    case 'o': {
                        return checkKeyword(lexer, 2, 1, "r", TOKEN_FOR);
                    }
                    case 'u': {
                        return checkKeyword(lexer, 2, 1, "n", TOKEN_FUN);
                    }
                }
            }
            break;
        }
        case 'i': {
            if (lexer->current - lexer->source == 6) {
                return checkKeyword(lexer, 1, 5, "mport", TOKEN_IMPORT);
            }
            if (lexer->current - lexer->source == 2) {
                switch (lexer->source[1]) {
                    case 'f': {
                        return TOKEN_IF;
                    }
                    case 'n': {
                        return TOKEN_IN;
                    }
                    case 's': {
                        return TOKEN_IS;
                    }
                }
            }
            break;
        }
        case 'n': {
            if (lexer->current - lexer->source > 1) {
                switch (lexer->source[1]) {
                    case 'i': {
                        return checkKeyword(lexer, 2, 1, "l", TOKEN_NIL);
                    }
                    case 'o': {
                        return checkKeyword(lexer, 2, 1, "t", TOKEN_NOT);
                    }
                }
            }
            break;
        }
        case 'o': {
            return checkKeyword(lexer, 1, 1, "r", TOKEN_OR);
        }
        case 'r': {
            return checkKeyword(lexer, 1, 5, "eturn", TOKEN_RETURN);
        }
        case 't': {
            if (lexer->current - lexer->source == 3) {
                return checkKeyword(lexer, 1, 2, "ry", TOKEN_TRY);
            }
            return checkKeyword(lexer, 1, 3, "rue", TOKEN_TRUE);
        }
        case 'v': {
            return checkKeyword(lexer, 1, 2, "ar", TOKEN_VAR);
        }
        case 'y': {
            return checkKeyword(lexer, 1, 4, "ield", TOKEN_YIELD);
        }
    }

    return TOKEN_IDENTIFIER;
}

static Token identifier(Lexer *lexer) {
    while (isAlpha(peek(lexer)) || isDigit(peek(lexer))) {
        nextChar(lexer);
    }

    return makeToken(lexer, identifierType(lexer));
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

Token noxLexToken(Lexer *lexer) {
    int nesting = 1;

    for (;;) {
        switch (peek(lexer)) {
            case ' ':
            case '\r':
            case '\t': {
                nextChar(lexer);
                continue;
            }
            case '\n': {
                lexer->line++;
                nextChar(lexer);
                continue;
            }
            case '/': {
                if (peekNext(lexer) == '/') {
                    nextChar(lexer);
                    nextChar(lexer);
                    // Skips the rest of a line-comment which goes until the end of the line.
                    while (peek(lexer) != '\n' && !isAtEnd(lexer)) {
                        nextChar(lexer);
                    }
                    continue;
                } else if (peekNext(lexer) == '*') {
                    nextChar(lexer);
                    nextChar(lexer);
                    // Skips the rest of a block-comment. Block comments can nest and need to be terminated properly.
                    while (nesting > 0) {
                        if (isAtEnd(lexer)) {
                            return errorToken(lexer, "Unterminated block comment.");
                        }

                        if (peek(lexer) == '\n') {
                            lexer->line++;
                        }

                        if (peek(lexer) == '/' && peekNext(lexer) == '*') {
                            nextChar(lexer);
                            nextChar(lexer);
                            nesting++;
                            continue;
                        }

                        if (peek(lexer) == '*' && peekNext(lexer) == '/') {
                            nextChar(lexer);
                            nextChar(lexer);
                            nesting--;
                            continue;
                        }

                        // Regular comment character.
                        nextChar(lexer);
                    }
                    continue;
                } else {
                    break;
                }
                break;
            }
            default:
                break;
        }
        break;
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
        case '(': {
            if (lexer->parenCount > 0) {
                lexer->parens[lexer->parenCount - 1]++;
            }
            return makeToken(lexer, TOKEN_LEFT_PAREN);
        }
        case ')': {
            // The paren that closes an interpolation continues its string.
            if (lexer->parenCount > 0 && --lexer->parens[lexer->parenCount - 1] == 0) {
                lexer->parenCount--;
                return string(lexer);
            }
            return makeToken(lexer, TOKEN_RIGHT_PAREN);
        }
        case '{': {
            return makeToken(lexer, TOKEN_LEFT_BRACE);
        }
        case '}': {
            return makeToken(lexer, TOKEN_RIGHT_BRACE);
        }
        case '[': {
            return makeToken(lexer, TOKEN_LEFT_BRACKET);
        }
        case ']': {
            return makeToken(lexer, TOKEN_RIGHT_BRACKET);
        }
        case ';': {
            return makeToken(lexer, TOKEN_SEMICOLON);
        }
        case ':': {
            return makeToken(lexer, TOKEN_COLON);
        }
        case '~': {
            return makeToken(lexer, TOKEN_TILDE);
        }
        case ',': {
            return makeToken(lexer, TOKEN_COMMA);
        }
        case '-': {
            if (matchChar(lexer, '>')) {
                return makeToken(lexer, TOKEN_ARROW);
            }
            return makeToken(lexer, matchChar(lexer, '=') ? TOKEN_MINUS_EQUAL : TOKEN_MINUS);
        }
        case '+': {
            return makeToken(lexer, matchChar(lexer, '=') ? TOKEN_PLUS_EQUAL : TOKEN_PLUS);
        }
        case '/': {
            return makeToken(lexer, matchChar(lexer, '=') ? TOKEN_SLASH_EQUAL : TOKEN_SLASH);
        }
        case '%': {
            return makeToken(lexer, matchChar(lexer, '=') ? TOKEN_PERCENT_EQUAL : TOKEN_PERCENT);
        }
        case '\\': {
            return makeToken(lexer, matchChar(lexer, '=') ? TOKEN_BACKSLASH_EQUAL : TOKEN_BACKSLASH);
        }
        case '*': {
            if (matchChar(lexer, '*')) {
                return makeToken(lexer, matchChar(lexer, '=') ? TOKEN_STAR_STAR_EQUAL : TOKEN_STAR_STAR);
            }
            return makeToken(lexer, matchChar(lexer, '=') ? TOKEN_STAR_EQUAL : TOKEN_STAR);
        }
        case '.': {
            if (matchChar(lexer, '.')) {
                return makeToken(lexer, matchChar(lexer, '=') ? TOKEN_DOT_DOT_EQUAL : TOKEN_DOT_DOT);
            }
            return makeToken(lexer, TOKEN_DOT);
        }
        case '#': {
            return makeToken(lexer, TOKEN_HASHTAG);
        }
        case '!': {
            return makeToken(lexer, matchChar(lexer, '=') ? TOKEN_BANG_EQUAL : TOKEN_BANG);
        }
        case '=': {
            return makeToken(lexer, matchChar(lexer, '=') ? TOKEN_EQUAL_EQUAL : TOKEN_EQUAL);
        }
        case '<': {
            if (matchChar(lexer, '<')) {
                return makeToken(lexer, matchChar(lexer, '=') ? TOKEN_LESS_LESS_EQUAL : TOKEN_LESS_LESS);
            }
            return makeToken(lexer, matchChar(lexer, '=') ? TOKEN_LESS_EQUAL : TOKEN_LESS);
        }
        case '>': {
            if (matchChar(lexer, '>')) {
                return makeToken(lexer, matchChar(lexer, '=') ? TOKEN_GREATER_GREATER_EQUAL : TOKEN_GREATER_GREATER);
            }
            return makeToken(lexer, matchChar(lexer, '=') ? TOKEN_GREATER_EQUAL : TOKEN_GREATER);
        }
        case '&': {
            if (matchChar(lexer, '&')) {
                return makeToken(lexer, TOKEN_AMP_AMP);
            }
            return makeToken(lexer, matchChar(lexer, '=') ? TOKEN_AMP_EQUAL : TOKEN_AMP);
        }
        case '|': {
            if (matchChar(lexer, '|')) {
                return makeToken(lexer, TOKEN_PIPE_PIPE);
            }
            return makeToken(lexer, matchChar(lexer, '=') ? TOKEN_PIPE_EQUAL : TOKEN_PIPE);
        }
        case '^': {
            return makeToken(lexer, matchChar(lexer, '=') ? TOKEN_CARET_EQUAL : TOKEN_CARET);
        }
        case '"': {
            return string(lexer);
        }
    }

    return errorToken(lexer, "Unexpected character.");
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
