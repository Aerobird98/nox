#include "chunk.h"

#include "memory.h"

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
}

void noxWriteChunk(VM *vm, Chunk *chunk, uint8_t byte, int line) {
    noxWriteByteArray(vm, &chunk->code, byte);
    noxWriteIntArray(vm, &chunk->lines, line);
}

int noxAddConstant(VM *vm, Chunk *chunk, Value value) {
    noxWriteValueArray(vm, &chunk->constants, value);
    return chunk->constants.count - 1;
}

void noxFreeChunk(VM *vm, Chunk *chunk) {
    noxFreeByteArray(vm, &chunk->code);
    noxFreeIntArray(vm, &chunk->lines);
    noxFreeValueArray(vm, &chunk->constants);
}
