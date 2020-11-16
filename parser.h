#ifndef nox_parser_h
#define nox_parser_h

#include "common.h"
#include "lexer.h"
#include "table.h"
#include "value.h"

typedef struct sLocal
{
    Token identifier;
    int depth;
    bool isUpvalue;
} Local;

typedef struct sUpvalue
{
    uint8_t index;
    bool isLocal;
} Upvalue;

typedef struct sCompiler
{
    struct sCompiler *enclosing;

    ObjFunction *function;

    Local locals[UINT8_COUNT];
    Upvalue upvalues[UINT8_COUNT];

    int localCount;
    int scopeDepth;
} Compiler;

typedef struct sParser
{
    Lexer lexer;

    Token current;
    Token previous;

    bool hadError;
    bool panicMode;

    Compiler *compiler;
} Parser;

typedef enum ePrecedence
{
    PREC_NONE,
    PREC_ASSIGNMENT, // =
    PREC_OR,         // or
    PREC_AND,        // and
    PREC_EQUALITY,   // == !=
    PREC_COMPARISON, // < > <= >=
    PREC_TERM,       // + - ~
    PREC_FACTOR,     // * /
    PREC_UNARY,      // not ! -
    PREC_CALL,       // ()
    PREC_PRIMARY
} Precedence;

typedef void (*ParseFn)(bool canAssign);

typedef struct sParseRule
{
    ParseFn prefix;
    ParseFn infix;
    Precedence precedence;
} ParseRule;

ObjFunction *compile(const char *source);

#endif
