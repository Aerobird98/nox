#ifndef nox_memory_h
#define nox_memory_h

#include "common.h"
#include "value.h"

void *noxReallocate(VM *vm, void *pointer, size_t oldSize, size_t newSize);

#define ALLOCATE(vm, type)                             (type *)noxReallocate(vm, NULL, 0, sizeof(type))
#define FREE(vm, type, pointer)                        noxReallocate(vm, pointer, sizeof(type), 0)
#define ALLOCATE_ARRAY(vm, type, count)                (type *)noxReallocate(vm, NULL, 0, sizeof(type) * (count))
#define GROW_CAPACITY(capacity)                        ((capacity) < ARRAY_MAX_CAPACITY ? ARRAY_MAX_CAPACITY : (capacity) * (ARRAY_GROW_FACTOR))
#define GROW_ARRAY(vm, type, pointer, oldCount, count) (type *)noxReallocate(vm, pointer, sizeof(type) * (oldCount), sizeof(type) * (count))
#define FREE_ARRAY(vm, type, pointer, oldCount)        noxReallocate(vm, pointer, sizeof(type) * (oldCount), 0)

/* Allocate through the configured allocator without counting the bytes or
   starting a collection. Aborts when out of memory. */
void *noxRawReallocate(VM *vm, void *pointer, size_t newSize);

void noxMarkObject(VM *vm, Obj *object);
void noxMarkValue(VM *vm, Value value);
void noxCollectGarbage(VM *vm);

#endif
