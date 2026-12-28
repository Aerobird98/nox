#ifndef nox_chunk_h
#define nox_chunk_h

#include "common.h"
#include "value.h"

// Every instruction, with how many values it pushes (positive) or pops
// (negative), and what follows it in the code (Operands). The effect of a
// call depends on its argument count and is applied separately. The enum, the
// table of what is known of each (noxOpInfo) and the VM's dispatch table are
// all made from this one list, so they cannot disagree.
#define NOX_OPCODES(X) \
    X(OP_CONSTANT, 1, CONSTANT)                                                               \
    X(OP_NIL, 1, NONE)                                                                        \
    X(OP_TRUE, 1, NONE)                                                                       \
    X(OP_FALSE, 1, NONE)                                                                      \
    X(OP_POP, -1, NONE)                                                                       \
    X(OP_GET_LOCAL, 1, LOCAL)                                                                 \
    X(OP_SET_LOCAL, -1, LOCAL)                                                                \
    X(OP_GET_UPVALUE, 1, UPVALUE)                                                             \
    X(OP_SET_UPVALUE, -1, UPVALUE)                                                            \
    X(OP_CLOSE_UPVALUE, -1, NONE)                                                             \
    X(OP_GET_GLOBAL, 1, GLOBAL)                                                               \
    X(OP_DEFINE_GLOBAL, -1, GLOBAL)                                                           \
    X(OP_SET_GLOBAL, -1, GLOBAL)                                                              \
    X(OP_EQUAL, -1, NONE)                                                                     \
    X(OP_NOT_EQUAL, -1, NONE)                                                                 \
    X(OP_GREATER, -1, NONE)                                                                   \
    X(OP_GREATER_EQUAL, -1, NONE)                                                             \
    X(OP_LESS, -1, NONE)                                                                      \
    X(OP_LESS_EQUAL, -1, NONE)                                                                \
    X(OP_ADD, -1, NONE)                                                                       \
    X(OP_SUBTRACT, -1, NONE)                                                                  \
    X(OP_MULTIPLY, -1, NONE)                                                                  \
    X(OP_DIVIDE, -1, NONE)                                                                    \
    X(OP_MODULO, -1, NONE)                                                                    \
    X(OP_INT_DIVIDE, -1, NONE)                                                                \
    X(OP_POWER, -1, NONE)                                                                     \
    X(OP_BIT_AND, -1, NONE)                                                                   \
    X(OP_BIT_OR, -1, NONE)                                                                    \
    X(OP_BIT_XOR, -1, NONE)                                                                   \
    X(OP_SHIFT_LEFT, -1, NONE)                                                                \
    X(OP_SHIFT_RIGHT, -1, NONE)                                                               \
    X(OP_BIT_NOT, 0, NONE)                                                                    \
    X(OP_NEW_LIST, 1, NONE)                                                                   \
    X(OP_LIST_APPEND, -1, NONE)                                                               \
    X(OP_NEW_MAP, 1, NONE)                                                                    \
    X(OP_MAP_INSERT, -2, NONE)                                                                \
    X(OP_GET_INDEX, -1, NONE)                                                                 \
    X(OP_SLICE, -2, NONE)                                                                     \
    X(OP_SET_INDEX, -3, NONE)                                                                 \
    X(OP_DUP2, 2, NONE)                                                                       \
    X(OP_DUP, 1, NONE)                                                                        \
    X(OP_UNPACK, 0, BYTE)                                                                     \
    X(OP_FOR_ITER, 0, ITERATE)                                                                \
    X(OP_IMPORT, 1, CONSTANT)                                                                 \
    X(OP_TRY, 0, JUMP)                                                                        \
    X(OP_END_TRY, 0, NONE)                                                                    \
    X(OP_YIELD, 0, NONE)                                                                      \
    X(OP_NOT, 0, NONE)                                                                        \
    X(OP_NEGATE, 0, NONE)                                                                     \
    X(OP_CONCAT, -1, NONE)                                                                    \
    X(OP_STRINGIFY, 0, NONE)                                                                  \
    X(OP_FORMAT, 0, FORMAT)                                                                   \
    X(OP_LENGTH, 0, NONE)                                                                     \
    X(OP_JUMP, 0, JUMP)                                                                       \
    X(OP_AND, 0, JUMP)                                                                        \
    X(OP_OR, 0, JUMP)                                                                         \
    X(OP_LOOP, 0, LOOP)                                                                       \
    X(OP_CALL, 0, BYTE)                                                                       \
    X(OP_CALL_SPREAD, 0, SPREAD)            /* `f(..list, x)` */                              \
    X(OP_METHOD, 1, CONSTANT)                                                                 \
    /* The same as OP_GET_INDEX, OP_SET_INDEX and OP_METHOD, for code written                 \
       outside the classes: a private member of an object or a class is an                    \
       error. The compiler uses them only where the key could be one. */                      \
    X(OP_GET_GUARDED, -1, NONE)                                                               \
    X(OP_SET_GUARDED, -3, NONE)                                                               \
    X(OP_METHOD_GUARDED, 1, CONSTANT)                                                         \
    /* `x.name` and `x.name = value` with the name as an operand: OP_CONSTANT                 \
       and OP_GET_INDEX or OP_SET_INDEX in one. Like OP_METHOD, they remember                 \
       in the two constants after the name where an object of the last class                  \
       seen keeps the field. */                                                               \
    X(OP_GET_FIELD, 0, CONSTANT)                                                              \
    X(OP_SET_FIELD, -2, CONSTANT)                                                             \
    X(OP_CLASS, 1, CONSTANT)                                                                  \
    X(OP_INHERIT, -1, NONE)                                                                   \
    X(OP_CLASS_METHOD, -1, CONSTANT)                                                          \
    X(OP_CLASS_FIELD, -1, CONSTANT)                                                           \
    X(OP_CLASS_REQUIRED, 0, CONSTANT)       /* A field without an initial value. */           \
    X(OP_CLASS_INITIALIZER, -1, NONE)                                                         \
    X(OP_FIELDS_END, 0, NONE)                                                                 \
    X(OP_IS, -1, NONE)                                                                        \
    X(OP_IN, -1, NONE)                                                                        \
    X(OP_CLOSURE, 1, CLOSURE)                                                                 \
    X(OP_RETURN, -1, NONE)                                                                    \
    /* Superinstructions: common pairs the compiler fuses into one. */                        \
    X(OP_ADD_CONST, 0, CONSTANT)            /* OP_CONSTANT + OP_ADD (a number constant) */    \
    X(OP_SUBTRACT_CONST, 0, CONSTANT)                                                         \
    X(OP_MULTIPLY_CONST, 0, CONSTANT)                                                         \
    X(OP_LESS_CONST, 0, CONSTANT)                                                             \
    X(OP_LESS_EQUAL_CONST, 0, CONSTANT)                                                       \
    X(OP_GREATER_CONST, 0, CONSTANT)                                                          \
    X(OP_GREATER_EQUAL_CONST, 0, CONSTANT)                                                    \
    X(OP_JUMP_IF_FALSE, -1, JUMP)           /* Pops the condition; jumps if it was falsey. */ \
    X(OP_JUMP_IF_GIVEN, -1, JUMP)           /* Pops an argument; jumps if it was given. */       \
    X(OP_RAISE, -1, NONE)                                                                     \
    /* Only under nox_set_debug: the event (NOX_HOOK_...) that happens here. Kept             \
       last: put among the others it cost method calls four instructions each. */             \
    X(OP_HOOK, 0, BYTE)

typedef enum eOpCode {
#define X(name, effect, operands) name,
    NOX_OPCODES(X)
#undef X
    OP_COUNT
} OpCode;

// What follows an instruction in the code. A number of two bytes has its
// high byte first.
typedef enum eOperands {
    OPERANDS_NONE,
    OPERANDS_BYTE,      // A number.
    OPERANDS_LOCAL,     // The slot of a local variable.
    OPERANDS_UPVALUE,   // The index of an upvalue.
    OPERANDS_CONSTANT,  // The index of a constant, in two bytes.
    OPERANDS_GLOBAL,    // The slot of a global variable, in two bytes.
    OPERANDS_JUMP,      // How far on it may jump, in two bytes.
    OPERANDS_LOOP,      // How far back it jumps, in two bytes.
    OPERANDS_ITERATE,   // The slot of the loop, its names, and a jump.
    OPERANDS_FORMAT,    // Flags (NOX_FORMAT_...), width and precision.
    OPERANDS_SPREAD,    // How many arguments, and in four bytes which of them
                        // to spread: the first by the lowest bit.
    OPERANDS_CLOSURE,   // A function's constant; two bytes for each upvalue.
} Operands;

typedef struct sOpInfo {
    const char *name;
    int effect;
    Operands operands;
} OpInfo;

extern const OpInfo noxOpInfo[OP_COUNT];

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

// Debug information: the name of a local variable, the stack slot it lives
// in and the range of instructions [start, end) over which it does. Slots are
// reused, so the offset of an instruction picks the variable.
typedef struct sLocalInfo {
    ObjString *name;
    int slot;
    int start;
    int end;
} LocalInfo;

typedef struct sChunk {
    ByteArray code;
    // The source line of each byte of the code, as runs: pairs of the offset
    // a run starts at and its line, in the order of the code. Read it with
    // noxChunkLine.
    IntArray lines;
    ValueArray constants;

    // Debug information. It sits beside the code and is only read when
    // reporting an error or printing the bytecode.
    LocalInfo *locals;
    int localCount;
    int localCapacity;
    ValueArray upvalueNames;  // The name of each upvalue, by its index.
} Chunk;

void noxInitByteArray(ByteArray *array);
void noxWriteByteArray(VM *vm, ByteArray *array, uint8_t value);
void noxFreeByteArray(VM *vm, ByteArray *array);

void noxInitIntArray(IntArray *array);
void noxWriteIntArray(VM *vm, IntArray *array, int value);
void noxFreeIntArray(VM *vm, IntArray *array);

void noxInitChunk(Chunk *chunk);
void noxWriteChunk(VM *vm, Chunk *chunk, uint8_t byte, int line);
// The source line of the byte at [offset].
int noxChunkLine(const Chunk *chunk, int offset);
// Drops the code from [offset] on, and its lines.
void noxTruncateChunk(Chunk *chunk, int offset);
// Moves the code from [offset] to the end of the chunk to [line].
void noxSetChunkLine(VM *vm, Chunk *chunk, int offset, int line);
int noxAddConstant(VM *vm, Chunk *chunk, Value value);
void noxFreeChunk(VM *vm, Chunk *chunk);

// Records a local variable that lives in [slot] from instruction [start] on
// and returns its index in chunk->locals, where its end is filled in later.
int noxAddLocalInfo(VM *vm, Chunk *chunk, ObjString *name, int slot, int start);
// The name of the local variable in [slot] at instruction [offset], or NULL.
ObjString *noxLocalName(Chunk *chunk, int slot, int offset);
// The name of upvalue [index], or NULL.
ObjString *noxUpvalueName(Chunk *chunk, int index);
// The offset of the instruction after the one at [offset].
int noxNextInstruction(Chunk *chunk, int offset);
// Where the instruction at [offset] may jump to; -1 for one that never does.
int noxJumpTarget(Chunk *chunk, int offset);

#endif
