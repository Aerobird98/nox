#ifndef vm_h
#define vm_h

#include "common.h"
#include "lexer.h"
#include "table.h"
#include "value.h"

struct sVM;

typedef struct sParser {
    Lexer *lexer;

    Token current;
    Token previous;

    bool hadError;
    bool panic;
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
    struct sCompiler *enclosing;

    struct sVM *vm;
    Parser *parser;

    ObjFunction *function;

    Local locals[UINT8_COUNT];
    int localCount;

    Upvalue upvalues[UINT8_COUNT];
    //int upvalueCount;

    int scopeDepth;
} Compiler;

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

typedef void (*ParseFn)(Compiler *compiler, bool canAssign);

typedef struct sParseRule {
    ParseFn prefix;
    ParseFn infix;
    Precedence precedence;
} ParseRule;

typedef enum eOpCode {
    OP_CONSTANT,
    OP_NIL,
    OP_TRUE,
    OP_FALSE,
    OP_POP,
    OP_GET_LOCAL,
    OP_SET_LOCAL,
    OP_GET_UPVALUE,
    OP_SET_UPVALUE,
    OP_CLOSE_UPVALUE,
    OP_GET_GLOBAL,
    OP_DEFINE_GLOBAL,
    OP_SET_GLOBAL,
    OP_EQUAL,
    OP_NOT_EQUAL,
    OP_GREATER,
    OP_GREATER_EQUAL,
    OP_LESS,
    OP_LESS_EQUAL,
    OP_ADD,
    OP_SUBTRACT,
    OP_MULTIPLY,
    OP_DIVIDE,
    OP_NOT,
    OP_NEGATE,
    OP_CONCAT,
    OP_JUMP,
    OP_AND,
    OP_OR,
    OP_LOOP,
    OP_CALL,
    OP_CLOSURE,
    OP_RETURN,
} OpCode;

typedef struct sCallFrame {
    ObjClosure *closure;
    uint8_t *ip;
    Value *slots;
} CallFrame;

typedef struct sVM {
    Compiler *compiler;

    CallFrame frames[FRAMES_MAX];
    int frameCount;

    Value stack[STACK_MAX];
    Value *stackTop;

    Table globals;
    Table strings;

    Obj *objects;
    ObjUpvalue *upvalues;
} VM;

typedef enum eEvalResult {
    EVAL_OK,
    EVAL_SYNTAX_ERROR,
    EVAL_RUNTIME_ERROR
} EvalResult;

void initVM(VM *vm);
void defineNative(VM *vm, const char *identifier, NativeFn native, int arity);
void freeVM(VM *vm);

EvalResult eval(VM *vm, const char *identifier, const char *source);

#endif
