#ifndef vm_h
#define vm_h

#include "common.h"
#include "lexer.h"

void *reallocate(void *pointer, size_t oldSize, size_t newSize);

#define ALLOCATE(type)                             (type *)reallocate(NULL, 0, sizeof(type))
#define FREE(type, pointer)                        reallocate(pointer, sizeof(type), 0)
#define ALLOCATE_ARRAY(type, count)                (type *)reallocate(NULL, 0, sizeof(type) * (count))
#define GROW_CAPACITY(capacity)                    ((capacity) < ARRAY_MAX_CAPACITY ? ARRAY_MAX_CAPACITY : (capacity) * (ARRAY_GROW_FACTOR))
#define GROW_ARRAY(type, pointer, oldCount, count) (type *)reallocate(pointer, sizeof(type) * (oldCount), sizeof(type) * (count))
#define FREE_ARRAY(type, pointer, oldCount)        reallocate(pointer, sizeof(type) * (oldCount), 0)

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
    OP_LENGTH,
    OP_JUMP,
    OP_AND,
    OP_OR,
    OP_LOOP,
    OP_CALL,
    OP_CLOSURE,
    OP_RETURN,
} OpCode;

struct sVM;

typedef enum eObjType {
    OBJ_STRING,
    OBJ_NATIVE,
    OBJ_FUNCTION,
    OBJ_UPVALUE,
    OBJ_CLOSURE
} ObjType;

typedef struct sObj {
    ObjType type;
    size_t size;
    struct sObj *next;
} Obj;

typedef enum eValueType {
    VAL_NUMBER,
    VAL_BOOL,
    VAL_NIL,
    VAL_OBJ
} ValueType;

typedef double Number;

typedef struct sValue {
    ValueType type;
    union uAs {
        bool boolean;
        Number number;
        Obj *obj;
    } As;
} Value;

typedef struct sValueArray {
    int count;
    int capacity;
    Value *values;
} ValueArray;

typedef struct sByteArray {
    int count;
    int capacity;
    uint8_t *values;
} ByteArray;

typedef struct sIntArray {
    int count;
    int capacity;
    int *values;
} IntArray;

typedef struct sChunk {
    ByteArray code;
    IntArray lines;
    ValueArray constants;
} Chunk;

typedef struct sObjString {
    Obj obj;
    int length;
    char *chars;
    uint32_t hash;
} ObjString;

typedef struct sField {
    ObjString *key;
    Value value;
} Field;

typedef struct sTable {
    int count;
    int capacity;
    Field *fields;
} Table;

typedef Value (*NativeFn)(struct sVM *vm, int argCount, Value *args);

typedef struct sObjNative {
    Obj obj;
    ObjString *identifier;
    NativeFn function;
} ObjNative;

typedef struct sObjFunction {
    Obj obj;
    ObjString *identifier;
    Chunk chunk;
    int arity;
    int upvalueCount;
} ObjFunction;

typedef struct sObjUpvalue {
    Obj obj;
    struct sObjUpvalue *next;
    Value *location;
    Value closed;
} ObjUpvalue;

typedef struct sObjClosure {
    Obj obj;
    ObjFunction *function;
    ObjUpvalue **upvalues;
    int upvalueCount;
} ObjClosure;

#define IS_NUMBER(value) ((value).type == VAL_NUMBER)
#define IS_BOOL(value)   ((value).type == VAL_BOOL)
#define IS_NIL(value)    ((value).type == VAL_NIL)
#define IS_OBJ(value)    ((value).type == VAL_OBJ)

#define AS_NUMBER(value) ((value).As.number)
#define AS_BOOL(value)   ((value).As.boolean)
#define AS_OBJ(value)    ((value).As.obj)

#define NUMBER_VAL(value) ((Value){VAL_NUMBER, {.number = value}})
#define BOOL_VAL(value)   ((Value){VAL_BOOL, {.boolean = value}})
#define NIL_VAL           ((Value){VAL_NIL, {.number = 0}})
#define OBJ_VAL(object)   ((Value){VAL_OBJ, {.obj = (Obj *)object}})

#define OBJ_TYPE(value) (AS_OBJ(value)->type)

static inline bool isObjType(Value value, ObjType type) {
    return IS_OBJ(value) && OBJ_TYPE(value) == type;
}

#define IS_OBJ_TYPE(value, type) (isObjType(value, type))

#define IS_STRING(value)   (IS_OBJ_TYPE(value, OBJ_STRING))
#define IS_NATIVE(value)   (IS_OBJ_TYPE(value, OBJ_NATIVE))
#define IS_FUNCTION(value) (IS_OBJ_TYPE(value, OBJ_FUNCTION))
#define IS_CLOSURE(value)  (IS_OBJ_TYPE(value, OBJ_CLOSURE))

#define AS_STRING(value)   ((ObjString *)AS_OBJ(value))
#define AS_NATIVE(value)   (((ObjNative *)AS_OBJ(value)))
#define AS_FUNCTION(value) ((ObjFunction *)AS_OBJ(value))
#define AS_CLOSURE(value)  ((ObjClosure *)AS_OBJ(value))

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
    // int upvalueCount;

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
    ObjUpvalue *upvalues;  // The list of open-upvalues (on stack).
} VM;

typedef enum eEvalResult {
    EVAL_OK,
    EVAL_SYNTAX_ERROR,
    EVAL_RUNTIME_ERROR
} EvalResult;

ObjString *copyString(VM *vm, const char *chars, int length);
ObjString *takeString(VM *vm, char *chars, int length);
ObjString *stringifyValue(VM *vm, Value value);

void initVM(VM *vm);
void defineNative(VM *vm, const char *identifier, NativeFn native);
void freeVM(VM *vm);

EvalResult eval(VM *vm, const char *identifier, const char *source);

#endif
