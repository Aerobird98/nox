#include "chunk.h"

#include "memory.h"

void noxInitByteArray(ByteArray *array) {
    array->values = NULL;
    array->capacity = 0;
    array->count = 0;
}

void noxWriteByteArray(ByteArray *array, uint8_t value) {
    if (array->capacity < array->count + 1) {
        int oldCapacity = array->capacity;
        array->capacity = GROW_CAPACITY(oldCapacity);

        array->values = GROW_ARRAY(uint8_t, array->values, oldCapacity, array->capacity);
    }

    array->values[array->count] = value;
    array->count++;
}

void noxFreeByteArray(ByteArray *array) {
    FREE_ARRAY(uint8_t, array->values, array->capacity);
    noxInitByteArray(array);
}

void noxInitIntArray(IntArray *array) {
    array->values = NULL;
    array->capacity = 0;
    array->count = 0;
}

void noxWriteIntArray(IntArray *array, int value) {
    if (array->capacity < array->count + 1) {
        int oldCapacity = array->capacity;
        array->capacity = GROW_CAPACITY(oldCapacity);

        array->values = GROW_ARRAY(int, array->values, oldCapacity, array->capacity);
    }

    array->values[array->count] = value;
    array->count++;
}

void noxFreeIntArray(IntArray *array) {
    FREE_ARRAY(int, array->values, array->capacity);
    noxInitIntArray(array);
}

/* Data Structures -> Bytecode Chunk */

void noxInitChunk(Chunk *chunk) {
    noxInitByteArray(&chunk->code);
    noxInitIntArray(&chunk->lines);
    noxInitValueArray(&chunk->constants);
}

void noxWriteChunk(Chunk *chunk, uint8_t byte, int line) {
    noxWriteByteArray(&chunk->code, byte);
    noxWriteIntArray(&chunk->lines, line);
}

int noxAddConstant(Chunk *chunk, Value value) {
    noxWriteValueArray(&chunk->constants, value);
    return chunk->constants.count - 1;
}

void noxFreeChunk(Chunk *chunk) {
    noxFreeByteArray(&chunk->code);
    noxFreeIntArray(&chunk->lines);
    noxFreeValueArray(&chunk->constants);
}
