#ifndef nox_lexer_h
#define nox_lexer_h

#include "common.h"

typedef enum eTokenType {
    // The brackets, each before the one that closes it.
    TOKEN_LEFT_PAREN,
    TOKEN_RIGHT_PAREN,
    TOKEN_LEFT_BRACE,
    TOKEN_RIGHT_BRACE,
    TOKEN_LEFT_BRACKET,
    TOKEN_RIGHT_BRACKET,
    TOKEN_COMMA,
    TOKEN_DOT,
    TOKEN_DOT_DOT,
    TOKEN_HASHTAG,
    TOKEN_MINUS,
    TOKEN_PLUS,
    TOKEN_SEMICOLON,
    TOKEN_COLON,
    TOKEN_ARROW,
    TOKEN_TILDE,
    TOKEN_SLASH,
    TOKEN_STAR,
    TOKEN_BANG,
    TOKEN_BANG_EQUAL,
    TOKEN_EQUAL_EQUAL,
    TOKEN_GREATER,
    TOKEN_GREATER_EQUAL,
    TOKEN_LESS,
    TOKEN_LESS_EQUAL,
    TOKEN_AMP,
    TOKEN_AMP_AMP,
    TOKEN_PIPE,
    TOKEN_PIPE_PIPE,
    TOKEN_PERCENT,
    TOKEN_STAR_STAR,
    TOKEN_CARET,
    TOKEN_LESS_LESS,
    TOKEN_GREATER_GREATER,
    TOKEN_BACKSLASH,
    // What assigns: `=`, then those that do something first (noxAssigns).
    TOKEN_EQUAL,
    TOKEN_PLUS_EQUAL,
    TOKEN_MINUS_EQUAL,
    TOKEN_STAR_EQUAL,
    TOKEN_SLASH_EQUAL,
    TOKEN_PERCENT_EQUAL,
    TOKEN_BACKSLASH_EQUAL,
    TOKEN_STAR_STAR_EQUAL,
    TOKEN_DOT_DOT_EQUAL,
    TOKEN_AMP_EQUAL,
    TOKEN_PIPE_EQUAL,
    TOKEN_CARET_EQUAL,
    TOKEN_LESS_LESS_EQUAL,
    TOKEN_GREATER_GREATER_EQUAL,
    TOKEN_IDENTIFIER,
    TOKEN_STRING,
    TOKEN_INTERPOLATION,
    TOKEN_NUMBER,
    // The words of the language.
    TOKEN_AND,
    TOKEN_NOT,
    TOKEN_ELSE,
    TOKEN_FALSE,
    TOKEN_FOR,
    TOKEN_FUN,
    TOKEN_IF,
    TOKEN_NIL,
    TOKEN_OR,
    TOKEN_RETURN,
    TOKEN_TRUE,
    TOKEN_VAR,
    TOKEN_DEF,
    TOKEN_BREAK,
    TOKEN_CONTINUE,
    TOKEN_MATCH,
    TOKEN_IN,
    TOKEN_TRY,
    TOKEN_DEFER,
    TOKEN_IMPORT,
    TOKEN_CLASS,
    TOKEN_IS,
    TOKEN_YIELD,
    TOKEN_ERROR,
    TOKEN_EOF
} TokenType;

static inline bool noxOpens(TokenType type) {
    return type == TOKEN_LEFT_PAREN || type == TOKEN_LEFT_BRACE || type == TOKEN_LEFT_BRACKET;
}
static inline bool noxCloses(TokenType type) {
    return type == TOKEN_RIGHT_PAREN || type == TOKEN_RIGHT_BRACE || type == TOKEN_RIGHT_BRACKET;
}
static inline bool noxAssigns(TokenType type) { return type >= TOKEN_EQUAL && type <= TOKEN_GREATER_GREATER_EQUAL; }

typedef struct sToken {
    TokenType type;
    const char *chars;
    int length;
    int line;
} Token;

// How deep string interpolations can nest: "a %("b %("c")")".
#define NOX_MAX_INTERPOLATION_NESTING 8

typedef struct sLexer {
    const char *source;
    const char *current;
    int line;
    // One counter of unclosed left parens per string interpolation being
    // lexed. The right paren that brings the innermost to zero ends the
    // interpolated expression and resumes its string.
    int parens[NOX_MAX_INTERPOLATION_NESTING];
    int parenCount;
} Lexer;

void noxInitLexer(Lexer *lexer, const char *source);
Token noxLexToken(Lexer *lexer);
// Goes past the comment that starts where the lexer is: one in slashes and
// stars may hold others. False if it does not end.
bool noxSkipComment(Lexer *lexer);

// A token, or a whole string with the interpolations in it, for tools that
// read the source as it is written (the formatter, the outline): a string
// is one piece of type TOKEN_STRING from its opening to its closing quote.
typedef struct sPiece {
    TokenType type;
    const char *start;
    const char *end;
    int line;
} Piece;

// The next piece; false at what the lexer refuses, which is in [error].
bool noxLexPiece(Lexer *lexer, Piece *piece, Token *error);

#endif
