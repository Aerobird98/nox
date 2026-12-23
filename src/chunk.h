#ifndef nox_chunk_h
#define nox_chunk_h

#include "common.h"
#include "value.h"

// Every instruction, with how many values it pushes (positive) or pops
// (negative). OP_CALL's effect depends on its argument count and is applied
// separately. The enum, the compiler's table of stack effects and the VM's
// dispatch table are all made from this one list, so they cannot disagree.
#define NOX_OPCODES(X) \
    X(OP_CONSTANT, 1)                                                                 \
    X(OP_NIL, 1)                                                                      \
    X(OP_TRUE, 1)                                                                     \
    X(OP_FALSE, 1)                                                                    \
    X(OP_POP, -1)                                                                     \
    X(OP_GET_LOCAL, 1)                                                                \
    X(OP_SET_LOCAL, 0)                                                                \
    X(OP_GET_UPVALUE, 1)                                                              \
    X(OP_SET_UPVALUE, 0)                                                              \
    X(OP_CLOSE_UPVALUE, -1)                                                           \
    X(OP_GET_GLOBAL, 1)                                                               \
    X(OP_DEFINE_GLOBAL, -1)                                                           \
    X(OP_SET_GLOBAL, 0)                                                               \
    X(OP_EQUAL, -1)                                                                   \
    X(OP_NOT_EQUAL, -1)                                                               \
    X(OP_GREATER, -1)                                                                 \
    X(OP_GREATER_EQUAL, -1)                                                           \
    X(OP_LESS, -1)                                                                    \
    X(OP_LESS_EQUAL, -1)                                                              \
    X(OP_ADD, -1)                                                                     \
    X(OP_SUBTRACT, -1)                                                                \
    X(OP_MULTIPLY, -1)                                                                \
    X(OP_DIVIDE, -1)                                                                  \
    X(OP_MODULO, -1)                                                                  \
    X(OP_INT_DIVIDE, -1)                                                              \
    X(OP_POWER, -1)                                                                   \
    X(OP_BIT_AND, -1)                                                                 \
    X(OP_BIT_OR, -1)                                                                  \
    X(OP_BIT_XOR, -1)                                                                 \
    X(OP_SHIFT_LEFT, -1)                                                              \
    X(OP_SHIFT_RIGHT, -1)                                                             \
    X(OP_BIT_NOT, 0)                                                                  \
    X(OP_NEW_LIST, 1)                                                                 \
    X(OP_LIST_APPEND, -1)                                                             \
    X(OP_NEW_MAP, 1)                                                                  \
    X(OP_MAP_INSERT, -2)                                                              \
    X(OP_GET_INDEX, -1)                                                               \
    X(OP_SLICE, -2)                                                                   \
    X(OP_SET_INDEX, -2)                                                               \
    X(OP_DUP2, 2)                                                                     \
    X(OP_DUP, 1)                                                                      \
    X(OP_UNPACK, 0)                                                                   \
    X(OP_FOR_ITER, 0)                                                                 \
    X(OP_IMPORT, 1)                                                                   \
    X(OP_TRY, 0)                                                                      \
    X(OP_END_TRY, 0)                                                                  \
    X(OP_YIELD, 0)                                                                    \
    X(OP_NOT, 0)                                                                      \
    X(OP_NEGATE, 0)                                                                   \
    X(OP_CONCAT, -1)                                                                  \
    X(OP_STRINGIFY, 0)                                                                \
    X(OP_FORMAT, 0)                                                                   \
    X(OP_LENGTH, 0)                                                                   \
    X(OP_JUMP, 0)                                                                     \
    X(OP_AND, 0)                                                                      \
    X(OP_OR, 0)                                                                       \
    X(OP_LOOP, 0)                                                                     \
    X(OP_CALL, 0)                                                                     \
    X(OP_METHOD, 1)                                                                   \
    /* The same as OP_GET_INDEX, OP_SET_INDEX and OP_METHOD, for code written         \
       outside the classes: a private member of an object or a class is an            \
       error. The compiler uses them only where the key could be one. */              \
    X(OP_GET_GUARDED, -1)                                                             \
    X(OP_SET_GUARDED, -2)                                                             \
    X(OP_METHOD_GUARDED, 1)                                                           \
    /* `x.name` and `x.name = value` with the name as an operand: OP_CONSTANT         \
       and OP_GET_INDEX or OP_SET_INDEX in one. Like OP_METHOD, they remember         \
       in the two constants after the name where an object of the last class          \
       seen keeps the field. */                                                       \
    X(OP_GET_FIELD, 0)                                                                \
    X(OP_SET_FIELD, -1)                                                               \
    X(OP_CLASS, 1)                                                                    \
    X(OP_INHERIT, -1)                                                                 \
    X(OP_CLASS_METHOD, -1)                                                            \
    X(OP_CLASS_FIELD, -1)                                                             \
    X(OP_CLASS_INITIALIZER, -1)                                                       \
    X(OP_FIELDS_END, 0)                                                               \
    X(OP_IS, -1)                                                                      \
    X(OP_IN, -1)                                                                      \
    X(OP_CLOSURE, 1)                                                                  \
    X(OP_RETURN, -1)                                                                  \
    /* Superinstructions: common pairs the compiler fuses into one. */                \
    X(OP_ADD_CONST, 0)              /* OP_CONSTANT + OP_ADD (a number constant) */    \
    X(OP_SUBTRACT_CONST, 0)                                                           \
    X(OP_MULTIPLY_CONST, 0)                                                           \
    X(OP_LESS_CONST, 0)                                                               \
    X(OP_LESS_EQUAL_CONST, 0)                                                         \
    X(OP_GREATER_CONST, 0)                                                            \
    X(OP_GREATER_EQUAL_CONST, 0)                                                      \
    X(OP_SET_LOCAL_POP, -1)         /* OP_SET_LOCAL + OP_POP */                       \
    X(OP_SET_UPVALUE_POP, -1)                                                         \
    X(OP_SET_GLOBAL_POP, -1)                                                          \
    X(OP_JUMP_IF_FALSE, -1)         /* Pops the condition; jumps if it was falsey. */ \
    X(OP_JUMP_IF_GIVEN, -1)         /* Pops an argument; jumps if the caller gave it. */ \
    /* Only under nox_set_debug: the event (NOX_HOOK_...) that happens here. Kept    \
       last: put among the others it cost method calls four instructions each. */   \
    X(OP_RAISE, -1)                                                                   \
    X(OP_HOOK, 0)

typedef enum eOpCode {
#define X(name, effect) name,
    NOX_OPCODES(X)
#undef X
    OP_COUNT
} OpCode;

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

#endif
