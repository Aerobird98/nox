#ifndef nox_chunk_h
#define nox_chunk_h

#include "common.h"
#include "value.h"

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
    OP_MODULO,
    OP_INT_DIVIDE,
    OP_POWER,
    OP_BIT_AND,
    OP_BIT_OR,
    OP_BIT_XOR,
    OP_SHIFT_LEFT,
    OP_SHIFT_RIGHT,
    OP_BIT_NOT,
    OP_NEW_LIST,
    OP_LIST_APPEND,
    OP_NEW_MAP,
    OP_MAP_INSERT,
    OP_GET_INDEX,
    OP_SLICE,
    OP_SET_INDEX,
    OP_DUP2,
    OP_DUP,
    OP_UNPACK,
    OP_FOR_ITER,
    OP_IMPORT,
    OP_TRY,
    OP_END_TRY,
    OP_YIELD,
    OP_NOT,
    OP_NEGATE,
    OP_CONCAT,
    OP_STRINGIFY,
    OP_LENGTH,
    OP_JUMP,
    OP_AND,
    OP_OR,
    OP_LOOP,
    OP_CALL,
    OP_METHOD,
    // The same as OP_GET_INDEX, OP_SET_INDEX and OP_METHOD, for code written
    // outside the classes: a private member of an object or a class is an
    // error. The compiler uses them only where the key could be one.
    OP_GET_GUARDED,
    OP_SET_GUARDED,
    OP_METHOD_GUARDED,
    // `x.name` and `x.name = value` with the name as an operand: OP_CONSTANT
    // and OP_GET_INDEX or OP_SET_INDEX in one. Like OP_METHOD, they remember
    // in the two constants after the name where an object of the last class
    // seen keeps the field.
    OP_GET_FIELD,
    OP_SET_FIELD,
    OP_CLASS,
    OP_INHERIT,
    OP_CLASS_METHOD,
    OP_CLASS_FIELD,
    OP_CLASS_INITIALIZER,
    OP_FIELDS_END,
    OP_IS,
    OP_IN,
    OP_CLOSURE,
    OP_RETURN,

    // Superinstructions: common pairs the compiler fuses into one.
    OP_ADD_CONST,            // OP_CONSTANT + OP_ADD (a number constant)
    OP_SUBTRACT_CONST,
    OP_MULTIPLY_CONST,
    OP_LESS_CONST,
    OP_LESS_EQUAL_CONST,
    OP_GREATER_CONST,
    OP_GREATER_EQUAL_CONST,
    OP_SET_LOCAL_POP,        // OP_SET_LOCAL + OP_POP
    OP_SET_UPVALUE_POP,
    OP_SET_GLOBAL_POP,
    OP_JUMP_IF_FALSE,        // Pops the condition; jumps if it was falsey.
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
