#ifndef memory_h
#define memory_h

#include "common.h"

void *reallocate(void *pointer, size_t oldSize, size_t newSize);

#define ALLOCATE(type)                             (type *)reallocate(NULL, 0, sizeof(type))
#define FREE(type, pointer)                        reallocate(pointer, sizeof(type), 0)
#define ALLOCATE_ARRAY(type, count)                (type *)reallocate(NULL, 0, sizeof(type) * (count))
#define GROW_CAPACITY(capacity)                    ((capacity) < ARRAY_MAX_CAPACITY ? ARRAY_MAX_CAPACITY : (capacity) * (ARRAY_GROW_FACTOR))
#define GROW_ARRAY(type, pointer, oldCount, count) (type *)reallocate(pointer, sizeof(type) * (oldCount), sizeof(type) * (count))
#define FREE_ARRAY(type, pointer, oldCount)        reallocate(pointer, sizeof(type) * (oldCount), 0)

#endif
