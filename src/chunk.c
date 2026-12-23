#include "chunk.h"

#include <limits.h>

#include "memory.h"
#include "vm.h"
#include "object.h"

const OpInfo noxOpInfo[OP_COUNT] = {
#define X(name, effect, operands) {#name, effect, OPERANDS_##operands},
    NOX_OPCODES(X)
#undef X
};

void noxInitByteArray(ByteArray *array) {
    array->values = NULL;
    array->capacity = 0;
    array->count = 0;
}

void noxWriteByteArray(VM *vm, ByteArray *array, uint8_t value) {
    if (array->capacity < array->count + 1) {
        int oldCapacity = array->capacity;
        array->capacity = GROW_CAPACITY(oldCapacity);

        array->values = GROW_ARRAY(vm, uint8_t, array->values, oldCapacity, array->capacity);
    }

    array->values[array->count] = value;
    array->count++;
}

void noxFreeByteArray(VM *vm, ByteArray *array) {
    FREE_ARRAY(vm, uint8_t, array->values, array->capacity);
    noxInitByteArray(array);
}

void noxInitIntArray(IntArray *array) {
    array->values = NULL;
    array->capacity = 0;
    array->count = 0;
}

void noxWriteIntArray(VM *vm, IntArray *array, int value) {
    if (array->capacity < array->count + 1) {
        int oldCapacity = array->capacity;
        array->capacity = GROW_CAPACITY(oldCapacity);

        array->values = GROW_ARRAY(vm, int, array->values, oldCapacity, array->capacity);
    }

    array->values[array->count] = value;
    array->count++;
}

void noxFreeIntArray(VM *vm, IntArray *array) {
    FREE_ARRAY(vm, int, array->values, array->capacity);
    noxInitIntArray(array);
}

/* Data Structures -> Bytecode Chunk */

void noxInitChunk(Chunk *chunk) {
    noxInitByteArray(&chunk->code);
    noxInitIntArray(&chunk->lines);
    noxInitValueArray(&chunk->constants);
    chunk->locals = NULL;
    chunk->localCount = 0;
    chunk->localCapacity = 0;
    noxInitValueArray(&chunk->upvalueNames);
}

// Notes that the code from [offset] on, the end of the chunk, is on [line].
static void startLine(VM *vm, Chunk *chunk, int offset, int line) {
    IntArray *lines = &chunk->lines;
    if (lines->count > 0 && lines->values[lines->count - 1] == line) {
        return;
    }
    noxWriteIntArray(vm, lines, offset);
    noxWriteIntArray(vm, lines, line);
}

void noxWriteChunk(VM *vm, Chunk *chunk, uint8_t byte, int line) {
    int offset = chunk->code.count;
    noxWriteByteArray(vm, &chunk->code, byte);
    startLine(vm, chunk, offset, line);
}

int noxChunkLine(const Chunk *chunk, int offset) {
    // The last run that starts at or before the offset.
    int low = 0;
    int high = chunk->lines.count / 2 - 1;
    while (low < high) {
        int middle = low + (high - low + 1) / 2;
        if (chunk->lines.values[middle * 2] <= offset) {
            low = middle;
        } else {
            high = middle - 1;
        }
    }
    return high < 0 ? 0 : chunk->lines.values[low * 2 + 1];
}

void noxTruncateChunk(Chunk *chunk, int offset) {
    chunk->code.count = offset;
    while (chunk->lines.count > 0 && chunk->lines.values[chunk->lines.count - 2] >= offset) {
        chunk->lines.count -= 2;
    }
}

void noxSetChunkLine(VM *vm, Chunk *chunk, int offset, int line) {
    int count = chunk->code.count;
    noxTruncateChunk(chunk, offset);
    chunk->code.count = count;
    if (offset < count) {
        startLine(vm, chunk, offset, line);
    }
}

int noxAddConstant(VM *vm, Chunk *chunk, Value value) {
    noxWriteValueArray(vm, &chunk->constants, value);
    return chunk->constants.count - 1;
}

void noxFreeChunk(VM *vm, Chunk *chunk) {
    noxFreeByteArray(vm, &chunk->code);
    noxFreeIntArray(vm, &chunk->lines);
    noxFreeValueArray(vm, &chunk->constants);
    FREE_ARRAY(vm, LocalInfo, chunk->locals, chunk->localCapacity);
    chunk->locals = NULL;
    chunk->localCount = 0;
    chunk->localCapacity = 0;
    noxFreeValueArray(vm, &chunk->upvalueNames);
}

int noxAddLocalInfo(VM *vm, Chunk *chunk, ObjString *name, int slot, int start) {
    if (chunk->localCapacity < chunk->localCount + 1) {
        int oldCapacity = chunk->localCapacity;
        chunk->localCapacity = GROW_CAPACITY(oldCapacity);
        chunk->locals = GROW_ARRAY(vm, LocalInfo, chunk->locals, oldCapacity, chunk->localCapacity);
    }

    LocalInfo *info = &chunk->locals[chunk->localCount];
    noxBarrierObject(vm, name);
    info->name = name;
    info->slot = slot;
    info->start = start;
    info->end = INT_MAX;  // Until its scope closes.
    return chunk->localCount++;
}

ObjString *noxLocalName(Chunk *chunk, int slot, int offset) {
    // The innermost of the variables that ever used the slot was added last.
    for (int i = chunk->localCount - 1; i >= 0; i--) {
        LocalInfo *info = &chunk->locals[i];
        if (info->slot == slot && info->start <= offset && offset < info->end) {
            return info->name;
        }
    }
    return NULL;
}

ObjString *noxUpvalueName(Chunk *chunk, int index) {
    if (index < 0 || index >= chunk->upvalueNames.count) {
        return NULL;
    }
    return AS_STRING(chunk->upvalueNames.values[index]);
}

int noxNextInstruction(Chunk *chunk, int offset) {
    uint8_t *code = chunk->code.values;
    if (code[offset] >= OP_COUNT) {
        return offset + 1;
    }

    switch (noxOpInfo[code[offset]].operands) {
        case OPERANDS_NONE:
            return offset + 1;
        case OPERANDS_BYTE:
        case OPERANDS_LOCAL:
        case OPERANDS_UPVALUE:
            return offset + 2;
        case OPERANDS_CONSTANT:
        case OPERANDS_GLOBAL:
        case OPERANDS_JUMP:
        case OPERANDS_LOOP:
            return offset + 3;
        case OPERANDS_FORMAT:
            return offset + 4;
        case OPERANDS_ITERATE:
            return offset + 5;
        case OPERANDS_CLOSURE: {
            int constant = (code[offset + 1] << 8) | code[offset + 2];
            ObjFunction *function = AS_FUNCTION(chunk->constants.values[constant]);
            return offset + 3 + 2 * function->upvalueCount;
        }
    }
    return offset + 1;
}

int noxJumpTarget(Chunk *chunk, int offset) {
    uint8_t *code = chunk->code.values;
    Operands operands = code[offset] < OP_COUNT ? noxOpInfo[code[offset]].operands : OPERANDS_NONE;
    if (operands != OPERANDS_JUMP && operands != OPERANDS_LOOP && operands != OPERANDS_ITERATE) {
        return -1;
    }

    // The distance is the last operand, counted from the next instruction.
    int next = noxNextInstruction(chunk, offset);
    int distance = (code[next - 2] << 8) | code[next - 1];
    return operands == OPERANDS_LOOP ? next - distance : next + distance;
}
