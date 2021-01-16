#ifndef vm_h
#define vm_h

#include "common.h"
#include "lexer.h"
#include "table.h"
#include "value.h"

typedef enum ePrecedence {
    PREC_NONE,
    PREC_ASSIGNMENT,  // =
    PREC_OR,          // or
    PREC_AND,         // and
    PREC_EQUALITY,    // == !=
    PREC_COMPARISON,  // < > <= >=
    PREC_TERM,        // + - ~
    PREC_FACTOR,      // * /
    PREC_UNARY,       // not ! -
    PREC_CALL,        // ()
    PREC_PRIMARY
} Precedence;

typedef void (*ParseFn)(bool canAssign);

typedef struct sParseRule {
    ParseFn prefix;
    ParseFn infix;
    Precedence precedence;
} ParseRule;

typedef struct sParser {
    Token current;
    Token previous;

    bool hadError;
    bool panicMode;
} Parser;

typedef struct sLocal {
    Token identifier;
    int depth;
    bool isUpvalue;
} Local;

typedef struct sUpvalue {
    uint8_t index;
    bool isLocal;
} Upvalue;

typedef struct sCompiler {
    struct sCompiler *enclosing;  // free? -> ??.
    ObjFunction *function;        // free? -> ??.

    Local locals[UINT8_COUNT];
    int localCount;

    Upvalue upvalues[UINT8_COUNT];
    //int upvalueCount;

    int scopeDepth;
} Compiler;

typedef struct sCallFrame {
    ObjClosure *closure;  // free? -> ??.
    uint8_t *ip;          // free? -> ??.
    Value *slots;         // free? -> ??.
} CallFrame;

typedef struct sVM {
    Lexer lexer;
    Parser parser;
    Compiler *compiler;  // free? -> ??.

    CallFrame frames[FRAMES_MAX];
    int frameCount;

    Value stack[STACK_MAX];
    Value *stackTop;  // free? -> ??.

    Table globals;
    Table strings;

    Obj *objects;          // free? -> ??.
    ObjUpvalue *upvalues;  // free? -> ??.
} VM;

typedef enum eEvalResult {
    EVAL_OK,
    EVAL_SYNTAX_ERROR,
    EVAL_RUNTIME_ERROR
} EvalResult;

ObjString *takeString(char *chars, int length);
ObjString *copyString(const char *chars, int length);

ObjUpvalue *allocateUpvalue(Value *slot);
ObjFunction *allocateFunction();
ObjClosure *allocateClosure(ObjFunction *function);

void initVM();
void freeVM();

EvalResult eval(const char *source);

#endif
