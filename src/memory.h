#ifndef nox_memory_h
#define nox_memory_h

#include "common.h"

void *noxReallocate(void *pointer, size_t oldSize, size_t newSize);

#define ALLOCATE(type)                             (type *)noxReallocate(NULL, 0, sizeof(type))
#define FREE(type, pointer)                        noxReallocate(pointer, sizeof(type), 0)
#define ALLOCATE_ARRAY(type, count)                (type *)noxReallocate(NULL, 0, sizeof(type) * (count))
#define GROW_CAPACITY(capacity)                    ((capacity) < ARRAY_MAX_CAPACITY ? ARRAY_MAX_CAPACITY : (capacity) * (ARRAY_GROW_FACTOR))
#define GROW_ARRAY(type, pointer, oldCount, count) (type *)noxReallocate(pointer, sizeof(type) * (oldCount), sizeof(type) * (count))
#define FREE_ARRAY(type, pointer, oldCount)        noxReallocate(pointer, sizeof(type) * (oldCount), 0)

#endif
