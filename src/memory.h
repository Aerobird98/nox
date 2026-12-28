#ifndef nox_memory_h
#define nox_memory_h

#include "common.h"
#include "value.h"

void *noxReallocate(VM *vm, void *pointer, size_t oldSize, size_t newSize);

#define ALLOCATE(vm, type)                             (type *)noxReallocate(vm, NULL, 0, sizeof(type))
#define FREE(vm, type, pointer)                        noxReallocate(vm, pointer, sizeof(type), 0)
#define ALLOCATE_ARRAY(vm, type, count)                (type *)noxReallocate(vm, NULL, 0, sizeof(type) * (count))
#define GROW_CAPACITY(capacity)                        ((capacity) < LIST_MIN_CAPACITY ? LIST_MIN_CAPACITY : (capacity) * (LIST_GROW_FACTOR))
#define GROW_ARRAY(vm, type, pointer, oldCount, count) (type *)noxReallocate(vm, pointer, sizeof(type) * (oldCount), sizeof(type) * (count))
#define FREE_ARRAY(vm, type, pointer, oldCount)        noxReallocate(vm, pointer, sizeof(type) * (oldCount), 0)

/* The address of a new last item of a LIST, all zeros. (The next one may
   move it.) */
#define ADD(vm, Type, list)                                                                     \
    ((list).values = (list).count < (list).capacity                                             \
                         ? (list).values                                                        \
                         : (Type *)noxGrowList(vm, (list).values, &(list).capacity, sizeof(Type)), \
     (Type *)memset(&(list).values[(list).count++], 0, sizeof(Type)))
#define FREE_LIST(vm, Type, list) FREE_ARRAY(vm, Type, (list).values, (list).capacity)
void *noxGrowList(VM *vm, void *values, int *capacity, size_t size);

/* Allocate through the configured allocator without counting the bytes or
   starting a collection. */
void *noxRawReallocate(VM *vm, void *pointer, size_t newSize);
/* A size for noxRawReallocate that noxReallocate may free later: one the
   pools do not serve. */
#define RAW_SIZE(size) ((size) > NOX_POOL_MAX ? (size) : (size_t)NOX_POOL_MAX + 1)
/* Gives the blocks of the pools back to the allocator, when the VM ends. */
void noxFreePools(VM *vm);
/* Like noxReallocate, but returns NULL when there is no memory, leaving
   [pointer] as it was. For large allocations whose failure the caller can
   turn into an error. */
void *noxTryReallocate(VM *vm, void *pointer, size_t oldSize, size_t newSize);
/* Whether an allocation of [size] bytes would succeed right now. Small
   sizes are not checked: the reserve covers those. Code that can raise an
   error asks this before a large allocation it cannot back out of. May
   start a collection. */
bool noxCanAllocate(VM *vm, size_t size);
/* The block kept for running out of memory (see memory.c). Acquiring may
   start a collection; false if the block cannot be had. */
bool noxAcquireReserve(VM *vm);
void noxReleaseReserve(VM *vm);

void noxMarkObject(VM *vm, Obj *object);
void noxMarkValue(VM *vm, Value value);
/* A full collection, start to finish. */
void noxCollectGarbage(VM *vm);
/* About [budget] units of collection work (one unit is roughly one byte of
   heap looked at). Returns whether this finished a cycle. */
bool noxCollectStep(VM *vm, size_t budget);
/* Has a marked object looked at again: for the ones the program rewrites
   wholesale, like a fiber whose stack was just saved into it. */
void noxRegray(VM *vm, Obj *object);
/* Keeps an object the sweep has not reached yet from being freed: an
   interned string that is in use again. */
void noxResurrect(VM *vm, Obj *object);

/* The write barrier. A reference stored into an object on the heap while a
   collection is marking must go through one of these (storing into a stack
   slot or a global needs nothing). */
#define noxBarrier(vm, value)                \
    do {                                     \
        if ((vm)->gcState == GC_MARK) {      \
            noxMarkValue(vm, value);         \
        }                                    \
    } while (0)
/* Moving items around inside a list (not just storing one, which the barrier
   covers) can carry an unmarked item into the part of a long list the
   collector has already done: this has it start that list over. */
#define noxListReordered(list) ((list)->scanned = 0)
#define noxBarrierObject(vm, object)                 \
    do {                                             \
        if ((vm)->gcState == GC_MARK) {              \
            noxMarkObject(vm, (Obj *)(object));      \
        }                                            \
    } while (0)
#ifdef NOX_GC_TRACE
void noxTraceReport(VM *vm);
#endif

// The running code went back to an earlier frame other than by an ordinary
// return the interpreter has just handled, or to tell the collector about
// that return: frames from the current top up are no longer untouched.
void noxStackUnwound(VM *vm);
// The VM's stack is now another thread of execution's.
void noxStackSwitched(VM *vm);

#endif
