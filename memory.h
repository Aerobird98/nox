#ifndef clox_memory_h
#define clox_memory_h

#include "common.h"
#include "object.h"

#define ARRAY_MAX_CAPACITY 8

#define ALLOCATE(type, count) (type *)reallocate(NULL, 0, sizeof(type) * (count))

#define FREE(type, pointer) reallocate(pointer, sizeof(type), 0)

#define GROW_CAPACITY(capacity) ((capacity) < ARRAY_MAX_CAPACITY ? ARRAY_MAX_CAPACITY : (capacity)*2)
#define GROW_ARRAY(type, pointer, oldCount, count) (type *)reallocate(pointer, sizeof(type) * (oldCount), sizeof(type) * (count))
#define FREE_ARRAY(type, pointer, oldCount) reallocate(pointer, sizeof(type) * (oldCount), 0)

void *reallocate(void *pointer, size_t oldSize, size_t newSize);

#endif