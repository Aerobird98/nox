#include "chunk.h"

#include <limits.h>

#include "memory.h"
#include "vm.h"
#include "object.h"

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

    switch (code[offset]) {
        case OP_GET_LOCAL:
        case OP_SET_LOCAL:
        case OP_SET_LOCAL_POP:
        case OP_GET_UPVALUE:
        case OP_SET_UPVALUE:
        case OP_SET_UPVALUE_POP:
        case OP_CALL:
        case OP_UNPACK:
        case OP_HOOK:
            return offset + 2;
        case OP_CONSTANT:
        case OP_GET_GLOBAL:
        case OP_DEFINE_GLOBAL:
        case OP_SET_GLOBAL:
        case OP_SET_GLOBAL_POP:
        case OP_IMPORT:
        case OP_METHOD:
        case OP_METHOD_GUARDED:
        case OP_GET_FIELD:
        case OP_SET_FIELD:
        case OP_CLASS:
        case OP_CLASS_METHOD:
        case OP_CLASS_FIELD:
        case OP_TRY:
        case OP_JUMP:
        case OP_JUMP_IF_FALSE:
        case OP_JUMP_IF_GIVEN:
        case OP_AND:
        case OP_OR:
        case OP_LOOP:
        case OP_ADD_CONST:
        case OP_SUBTRACT_CONST:
        case OP_MULTIPLY_CONST:
        case OP_LESS_CONST:
        case OP_LESS_EQUAL_CONST:
        case OP_GREATER_CONST:
        case OP_GREATER_EQUAL_CONST:
            return offset + 3;
        case OP_FORMAT:
            return offset + 4;
        case OP_FOR_ITER:
            return offset + 5;
        case OP_CLOSURE: {
            int constant = (code[offset + 1] << 8) | code[offset + 2];
            ObjFunction *function = AS_FUNCTION(chunk->constants.values[constant]);
            return offset + 3 + 2 * function->upvalueCount;
        }
        default:
            return offset + 1;
    }
}
