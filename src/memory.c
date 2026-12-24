#include "memory.h"

#include <limits.h>
#include <string.h>

#include "compiler.h"
#include "object.h"
#include "table.h"
#include "vm.h"

#ifdef DEBUG
    #include "debug.h"
#endif

// NOX_GC_TRACE: time every uninterrupted piece of collector work and print a
// summary when the VM is freed (see docs/building.md).
#ifdef NOX_GC_TRACE
    #include <time.h>

static double traceNow(void) {
    return (double)clock() * 1000.0 / CLOCKS_PER_SEC;
}

static void traceBegin(VM *vm) {
    // The heap is at its largest right before the collector frees something.
    if (vm->bytesAllocated > vm->gcTrace.peak) {
        vm->gcTrace.peak = vm->bytesAllocated;
    }
    vm->gcTrace.start = traceNow();
}

static void traceEnd(VM *vm) {
    double elapsed = traceNow() - vm->gcTrace.start;
    vm->gcTrace.total += elapsed;
    vm->gcTrace.pauses++;
    if (elapsed > vm->gcTrace.longest) {
        vm->gcTrace.longest = elapsed;
    }
}

void noxTraceReport(VM *vm) {
    fprintf(stderr, "gc: %d cycles, %d pauses, longest %.3f ms, total %.1f ms, peak heap %.1f MB\n", vm->gcTrace.cycles,
            vm->gcTrace.pauses, vm->gcTrace.longest, vm->gcTrace.total, (double)vm->gcTrace.peak / (1024.0 * 1024.0));
}
#else
    #define traceBegin(vm) ((void)0)
    #define traceEnd(vm)   ((void)0)
#endif

static void collectStep(VM *vm, size_t budget);

/* Running out of memory

   The allocator may return NULL at any allocation, and the code that asked
   has no way to go on without the memory: unwinding from here would take a
   longjmp, which Nox does not use. So the VM keeps a block in reserve. When
   the allocator fails, even after a full collection, the reserve goes back
   to it: that is what the script runs on until its next loop iteration or
   call, where it is stopped with an "Out of memory" error no try block
   catches (see pollSignals in vm.c). The reserve is taken again before the
   host's next call runs.

   That covers the many small allocations. A large one would not fit in the
   reserve, so the code about to make one asks first (noxCanAllocate) and
   raises an ordinary error when there is no room.

   Only when the reserve is gone too is there nothing left to do: the host's
   fatal callback is told, and the process ends. */

#if NOX_POOL
static bool poolTrim(VM *vm);
#endif

static void *outOfMemory(VM *vm, void *pointer, size_t newSize, bool collect, bool mayFail) {
    void *result;

    // Free what garbage there is and try once more.
    if (collect && !vm->gcRunning) {
        noxCollectGarbage(vm);
        result = vm->config.reallocate(pointer, newSize, vm->config.userData);
        if (result != NULL) {
            return result;
        }
    }
#if NOX_POOL
    // The pools may hold blocks nothing uses.
    if (poolTrim(vm)) {
        result = vm->config.reallocate(pointer, newSize, vm->config.userData);
        if (result != NULL) {
            return result;
        }
    }
#endif
    if (mayFail) {
        return NULL;
    }

    if (vm->reserve != NULL) {
        noxReleaseReserve(vm);
        vm->memoryFailed = true;
        vm->poll = 0;
        result = vm->config.reallocate(pointer, newSize, vm->config.userData);
        if (result != NULL) {
            return result;
        }
    }

    if (vm->config.fatal != NULL) {
        vm->config.fatal(vm, "Out of memory");
    }
    fprintf(stderr, "Out of memory.\n");
    abort();
}

// From the host's allocator, with what running out of memory takes.
static void *hostReallocate(VM *vm, void *pointer, size_t newSize, bool mayFail) {
    void *result = vm->config.reallocate(pointer, newSize, vm->config.userData);
    if (result == NULL && newSize > 0) {
        result = outOfMemory(vm, pointer, newSize, true, mayFail);
    }
    return result;
}

/* Pools

   Most allocations are small and short-lived: objects, short strings, the
   first few slots of a list. A general allocator spends a few hundred
   instructions on each and puts a header in front of it. So allocations of
   up to NOX_POOL_MAX bytes are served here instead, the way CPython's
   allocator does it:

   - The host's allocator is asked for a block of NOX_POOL_BLOCK bytes at a
     time. A block is cut into pages of NOX_POOL_PAGE bytes, which start at
     multiples of that size: the page of a piece is found from its address.
   - A page serves one size (sizes are rounded up to a multiple of
     NOX_POOL_STEP). It hands out its pieces from front to back, then the
     ones that came back, which it keeps in a list threaded through them.
     A piece has no header.
   - A page whose pieces are all free again can serve any other size, and a
     block whose pages are all free goes back to the host's allocator. One
     page's worth is kept, so that a program at the edge of needing a block
     does not ask for it over and over.

   Every caller of noxReallocate passes the old size, which is what tells a
   pooled piece from an allocation of the host's. A block is no larger than
   the reserve, so running out of memory works as for any other allocation
   (see above); before the reserve is touched, the free blocks are returned. */

#if NOX_POOL

    #if NOX_POOL_BLOCK > NOX_MEMORY_RESERVE || NOX_POOL_BLOCK < 3 * NOX_POOL_PAGE
        #error "NOX_POOL_BLOCK must be at least three pages and at most NOX_MEMORY_RESERVE."
    #endif

    #define POOL_INDEX(size) (((size) - 1) / NOX_POOL_STEP)

typedef struct sPoolBlock PoolBlock;

// The start of every page. Its size is a multiple of NOX_POOL_STEP, so the
// pieces after it are aligned for any object.
typedef struct sPoolPage {
    // Among the pages of its size that have a free piece, or the pages
    // that are entirely free.
    struct sPoolPage *next;
    struct sPoolPage *prev;
    PoolBlock *block;
    void *free;      // Pieces that came back.
    uint32_t fresh;  // Where the pieces never handed out begin.
    uint32_t used;   // Pieces handed out.
    uint32_t size;   // Of a piece.
    uint32_t padding;
} PoolPage;

struct sPoolBlock {
    PoolBlock *next;
    PoolBlock *prev;
    char *pages;  // The first page.
    int pageCount;
    int freeCount;  // Pages that are entirely free.
};

    #define PAGE_OF(piece)     ((PoolPage *)((uintptr_t)(piece) & ~(uintptr_t)(NOX_POOL_PAGE - 1)))
    #define PAGE_IS_FULL(page) ((page)->free == NULL && (page)->fresh + (page)->size > NOX_POOL_PAGE)

static void pageLink(PoolPage **list, PoolPage *page) {
    page->prev = NULL;
    page->next = *list;
    if (*list != NULL) {
        (*list)->prev = page;
    }
    *list = page;
}

static void pageUnlink(PoolPage **list, PoolPage *page) {
    if (page->prev != NULL) {
        page->prev->next = page->next;
    } else {
        *list = page->next;
    }
    if (page->next != NULL) {
        page->next->prev = page->prev;
    }
}

// Gives a block whose pages are all free back to the host's allocator.
static void blockFree(VM *vm, PoolBlock *block) {
    PoolPage **empty = (PoolPage **)&vm->poolEmpty;
    for (int i = 0; i < block->pageCount; i++) {
        pageUnlink(empty, (PoolPage *)(block->pages + (size_t)i * NOX_POOL_PAGE));
    }
    vm->poolEmptyCount -= block->pageCount;

    if (block->prev != NULL) {
        block->prev->next = block->next;
    } else {
        vm->poolBlocks = block->next;
    }
    if (block->next != NULL) {
        block->next->prev = block->prev;
    }
    vm->config.reallocate(block, 0, vm->config.userData);
}

// Returns every block that is entirely free: there is no memory to spare.
static bool poolTrim(VM *vm) {
    bool freed = false;
    PoolBlock *block = (PoolBlock *)vm->poolBlocks;
    while (block != NULL) {
        PoolBlock *next = block->next;
        if (block->freeCount == block->pageCount) {
            blockFree(vm, block);
            freed = true;
        }
        block = next;
    }
    return freed;
}

static void *poolAllocate(VM *vm, size_t size, bool mayFail) {
    size_t index = POOL_INDEX(size);
    PoolPage **pages = (PoolPage **)&vm->poolPages[index];
    PoolPage *page = *pages;

    if (page == NULL) {
        PoolPage **empty = (PoolPage **)&vm->poolEmpty;
        if (*empty == NULL) {
            // This may collect, and the collector may free pieces, even
            // of this very size: the new block is put to use all the same.
            char *memory = (char *)hostReallocate(vm, NULL, NOX_POOL_BLOCK, mayFail);
            if (memory == NULL) {
                return NULL;
            }
            PoolBlock *block = (PoolBlock *)memory;
            uintptr_t first = ((uintptr_t)(memory + sizeof(PoolBlock)) + NOX_POOL_PAGE - 1) & ~(uintptr_t)(NOX_POOL_PAGE - 1);
            block->pages = (char *)first;
            block->pageCount = (int)((size_t)(memory + NOX_POOL_BLOCK - block->pages) / NOX_POOL_PAGE);
            block->freeCount = block->pageCount;
            block->prev = NULL;
            block->next = (PoolBlock *)vm->poolBlocks;
            if (block->next != NULL) {
                block->next->prev = block;
            }
            vm->poolBlocks = block;
            for (int i = block->pageCount - 1; i >= 0; i--) {
                PoolPage *fresh = (PoolPage *)(block->pages + (size_t)i * NOX_POOL_PAGE);
                fresh->block = block;
                pageLink(empty, fresh);
            }
            vm->poolEmptyCount += block->pageCount;
            // The collection may have given this size a page meanwhile.
            page = *pages;
        }
        if (page == NULL) {
            page = *empty;
            NOX_ASSERT(page != NULL);  // A block has at least one page.
            pageUnlink(empty, page);
            vm->poolEmptyCount--;
            page->block->freeCount--;
            page->free = NULL;
            page->fresh = (uint32_t)sizeof(PoolPage);
            page->used = 0;
            page->size = (uint32_t)((index + 1) * NOX_POOL_STEP);
            pageLink(pages, page);
        }
    }

    void *piece = page->free;
    if (piece != NULL) {
        page->free = *(void **)piece;
    } else {
        piece = (char *)page + page->fresh;
        page->fresh += page->size;
    }
    page->used++;
    if (PAGE_IS_FULL(page)) {
        pageUnlink(pages, page);
    }
    return piece;
}

static void poolRelease(VM *vm, void *piece) {
    PoolPage *page = PAGE_OF(piece);
    PoolPage **pages = (PoolPage **)&vm->poolPages[POOL_INDEX(page->size)];

    if (PAGE_IS_FULL(page)) {
        pageLink(pages, page);
    }
    *(void **)piece = page->free;
    page->free = piece;

    if (--page->used == 0) {
        PoolBlock *block = page->block;
        pageUnlink(pages, page);
        pageLink((PoolPage **)&vm->poolEmpty, page);
        vm->poolEmptyCount++;
        block->freeCount++;
        if (block->freeCount == block->pageCount && vm->poolEmptyCount > block->pageCount) {
            blockFree(vm, block);
        }
    }
}

#endif

void noxFreePools(VM *vm) {
#if NOX_POOL
    PoolBlock *block = (PoolBlock *)vm->poolBlocks;
    while (block != NULL) {
        PoolBlock *next = block->next;
        vm->config.reallocate(block, 0, vm->config.userData);
        block = next;
    }
#endif
    for (int i = 0; i < NOX_POOL_MAX / NOX_POOL_STEP; i++) {
        vm->poolPages[i] = NULL;
    }
    vm->poolEmpty = NULL;
    vm->poolEmptyCount = 0;
    vm->poolBlocks = NULL;
}

static void *reallocate(VM *vm, void *pointer, size_t oldSize, size_t newSize, bool mayFail) {
    // What is given back was counted when it was taken.
    NOX_ASSERT(newSize >= oldSize || vm->bytesAllocated >= oldSize - newSize);
    NOX_ASSERT(pointer != NULL || oldSize == 0);
    vm->bytesAllocated += newSize - oldSize;

    if (newSize > oldSize && !vm->gcStopped && !vm->gcRunning) {
#if defined(NOX_STRESS_GC) && NOX_STRESS_GC > 1
        // A sliver of the collection on every allocation, cycle after cycle:
        // the mutator gets in between at every possible point.
        collectStep(vm, NOX_STRESS_GC - 1);
#elif defined(NOX_STRESS_GC)
        noxCollectGarbage(vm);
#else
        if (vm->gcState != GC_PAUSE) {
            // A cycle is under way: it advances with the allocation.
            vm->gcDebt += newSize - oldSize;
            if (vm->gcDebt >= GC_STEP_BYTES) {
                // One large allocation must not turn into one long step:
                // what is over the limit is paid for by the allocations
                // that follow, a step each.
                size_t paid = vm->gcDebt > GC_STEP_MAX_BYTES ? GC_STEP_MAX_BYTES : vm->gcDebt;
                collectStep(vm, paid / 100 * vm->gcStepMultiplier);
                vm->gcDebt = vm->gcState == GC_PAUSE ? 0 : vm->gcDebt - paid;
            }
        } else if (vm->bytesAllocated > vm->nextGC) {
            vm->gcDebt = 0;
            collectStep(vm, GC_STEP_BYTES / 100 * vm->gcStepMultiplier);
        }
#endif
    }

    // Over the host's limit even after collecting: the allocation still
    // goes through, and the script is stopped with an "Out of memory"
    // error at its next loop iteration or call. The limit holds
    // even when the host has stopped the automatic steps.
    size_t maxHeap = vm->config.maxHeap;
    if (maxHeap != 0 && newSize > oldSize && vm->bytesAllocated > maxHeap &&
        !vm->heapExceeded && !vm->gcRunning) {
        // A full collection: what a cycle under way has not swept yet
        // must not count against the script.
        noxCollectGarbage(vm);
        if (vm->bytesAllocated > maxHeap) {
            vm->heapExceeded = true;
            vm->poll = 0;
        }
    }

#if NOX_POOL
    bool oldPooled = pointer != NULL && oldSize <= NOX_POOL_MAX;
    bool newPooled = newSize != 0 && newSize <= NOX_POOL_MAX;
    if (oldPooled || newPooled) {
        if (oldPooled && newPooled && POOL_INDEX(oldSize) == POOL_INDEX(newSize)) {
            return pointer;
        }

        // Between two pools, or a pool and the allocator: a new piece, the
        // bytes copied over, and the old piece back where it came from.
        void *result = NULL;
        if (newPooled) {
            result = poolAllocate(vm, newSize, mayFail);
        } else if (newSize != 0) {
            result = hostReallocate(vm, NULL, newSize, mayFail);
        }
        if (result == NULL && newSize != 0) {
            vm->bytesAllocated -= newSize - oldSize;
            return NULL;
        }
        if (pointer != NULL) {
            if (result != NULL) {
                memcpy(result, pointer, oldSize < newSize ? oldSize : newSize);
            }
            if (oldPooled) {
                poolRelease(vm, pointer);
            } else {
                vm->config.reallocate(pointer, 0, vm->config.userData);
            }
        }
        return result;
    }
#endif

    void *result = hostReallocate(vm, pointer, newSize, mayFail);
    if (result == NULL && newSize > 0) {
        vm->bytesAllocated -= newSize - oldSize;
    }
    return result;
}

void *noxReallocate(VM *vm, void *pointer, size_t oldSize, size_t newSize) {
    return reallocate(vm, pointer, oldSize, newSize, false);
}

void *noxTryReallocate(VM *vm, void *pointer, size_t oldSize, size_t newSize) {
    return reallocate(vm, pointer, oldSize, newSize, true);
}

void *noxRawReallocate(VM *vm, void *pointer, size_t newSize) {
    void *result = vm->config.reallocate(pointer, newSize, vm->config.userData);
    if (result == NULL && newSize > 0) {
        result = outOfMemory(vm, pointer, newSize, false, false);
    }

    return result;
}

bool noxAcquireReserve(VM *vm) {
    if (vm->reserve == NULL) {
        vm->reserve = vm->config.reallocate(NULL, NOX_MEMORY_RESERVE, vm->config.userData);
        if (vm->reserve == NULL) {
            noxCollectGarbage(vm);
            vm->reserve = vm->config.reallocate(NULL, NOX_MEMORY_RESERVE, vm->config.userData);
        }
    }
    return vm->reserve != NULL;
}

void noxReleaseReserve(VM *vm) {
    if (vm->reserve != NULL) {
        vm->config.reallocate(vm->reserve, 0, vm->config.userData);
        vm->reserve = NULL;
    }
}

bool noxCanAllocate(VM *vm, size_t size) {
    if (size < NOX_LARGE_ALLOCATION) {
        return true;
    }

    // Not past the host's limit either.
    size_t maxHeap = vm->config.maxHeap;
    if (maxHeap != 0 && vm->bytesAllocated + size > maxHeap) {
        noxCollectGarbage(vm);
        if (vm->bytesAllocated + size > maxHeap) {
            return false;
        }
    }

    void *probe = vm->config.reallocate(NULL, size, vm->config.userData);
    if (probe == NULL) {
        noxCollectGarbage(vm);
        probe = vm->config.reallocate(NULL, size, vm->config.userData);
        if (probe == NULL) {
            return false;
        }
    }
    vm->config.reallocate(probe, 0, vm->config.userData);
    return true;
}

/* Garbage collector: an incremental tri-color mark-sweep collector.

   A cycle is cut into small steps that run from the allocator, so the program
   never stops for a whole collection:

   GC_PAUSE  Nothing to do until the heap has grown enough.
   GC_MARK   The roots are marked, then the gray stack is worked off a little
             at a time. Meanwhile the program keeps changing objects, so every
             reference stored into a heap object is marked on the way in
             (noxBarrier): a black object never points to a white one. The
             stacks are not guarded like that; they are marked again when
             the gray stack runs dry, which ends the phase once nothing new
             is left over (finishMarking).
   GC_SWEEP  The object list is walked a little at a time and what stayed
             white is freed.

   There are two whites. Objects are born with the current one. When marking
   ends the other becomes current, so "dead" is the old white: an object made
   during the sweep is never mistaken for garbage, wherever the sweep is. */

#define OTHER_WHITE(vm) ((uint8_t)(1 - (vm)->gcWhite))

// The gray stack is allocated with the system allocator directly, so growing
// it never triggers a nested collection.
static void pushGray(VM *vm, Obj *object) {
    if (vm->grayCapacity < vm->grayCount + 1) {
        vm->grayCapacity = GROW_CAPACITY(vm->grayCapacity);
        vm->grayStack = (Obj **)noxRawReallocate(vm, vm->grayStack, sizeof(Obj *) * vm->grayCapacity);
    }

    vm->grayStack[vm->grayCount++] = object;
}

#ifdef NOX_STRESS_GC
static int compareAddresses(const void *a, const void *b) {
    uintptr_t x = (uintptr_t)*(Obj *const *)a;
    uintptr_t y = (uintptr_t)*(Obj *const *)b;
    return x < y ? -1 : x > y ? 1 : 0;
}

// Stops the program if [object] is not one of the heap's objects: something
// still refers to an object that was freed, or to memory that never was one.
static void checkInHeap(VM *vm, Obj *object, const char *what) {
    if (bsearch(&object, vm->gcHeapIndex, (size_t)vm->gcHeapCount, sizeof(Obj *), compareAddresses) == NULL) {
        fprintf(stderr, "GC invariant broken: %s refers to %p, which is not an object of the heap.\n", what, (void *)object);
        abort();
    }
}
#endif

void noxMarkObject(VM *vm, Obj *object) {
#ifdef NOX_STRESS_GC
    if (vm->gcVerifying == GC_VERIFY_HEAP) {
        if (object != NULL) {
            checkInHeap(vm, object, "a live object or a root");
        }
        return;
    }
#endif
    if (object == NULL || object->mark == GC_BLACK) {
        return;
    }

#ifdef NOX_STRESS_GC
    if (vm->gcVerifying) {
        fprintf(stderr, "GC invariant broken: a marked object refers to an unmarked one (type %d).\n", (int)object->type);
        abort();
    }
#endif

    object->mark = GC_BLACK;
    pushGray(vm, object);
}

void noxMarkValue(VM *vm, Value value) {
    if (IS_OBJ(value)) {
        noxMarkObject(vm, AS_OBJ(value));
    }
}

void noxRegray(VM *vm, Obj *object) {
    if (vm->gcState == GC_MARK && object->mark == GC_BLACK) {
        pushGray(vm, object);
    }
}

void noxResurrect(VM *vm, Obj *object) {
    if (vm->gcState == GC_SWEEP && object->mark == OTHER_WHITE(vm)) {
        object->mark = vm->gcWhite;
    }
}

static void markArray(VM *vm, ValueArray *array) {
    for (int i = 0; i < array->count; i++) {
        noxMarkValue(vm, array->values[i]);
    }
    vm->gcWork += (size_t)array->count * sizeof(Value);
}

static void markTable(VM *vm, Table *table) {
    for (int i = 0; i < table->capacity; i++) {
        Field *field = &table->fields[i];
        noxMarkObject(vm, (Obj *)field->key);
        noxMarkValue(vm, field->value);
    }
    vm->gcWork += (size_t)table->capacity * sizeof(Field);
}

static void markExecState(VM *vm, ExecState *state) {
    for (Value *slot = state->stack; slot < state->stackTop; slot++) {
        noxMarkValue(vm, *slot);
    }
    for (int i = 0; i < state->frameCount; i++) {
        noxMarkObject(vm, (Obj *)state->frames[i].closure);
        noxMarkObject(vm, (Obj *)state->frames[i].module);
    }
    for (ObjUpvalue *upvalue = state->upvalues; upvalue != NULL; upvalue = upvalue->next) {
        noxMarkObject(vm, (Obj *)upvalue);
    }
    vm->gcWork += (size_t)(state->stackTop - state->stack) * sizeof(Value) + (size_t)state->frameCount * sizeof(CallFrame);
}

// A long run of references inside one object (a list's items, a map's
// entries, a parked fiber's stack) is marked a piece at a time, so that no
// single object holds the program up for long. [*scanned] is how far the
// object has got; this picks the next piece, returns its end and puts its
// start in [*start]. While something is left, the object waits on the gray
// stack under the contents of the piece just picked, so the stack never
// holds more than a piece of it.
//
// Storing into the object is covered by the write barrier. Code that moves
// references toward the front, or replaces them wholesale, sets [*scanned]
// back to 0 to have the object start over.
static int nextPiece(VM *vm, Obj *object, int *scanned, int count, int piece, int *start) {
    if (vm->gcVerifying) {
        *start = 0;
        return count;
    }

    *start = *scanned > count ? 0 : *scanned;
    int end = count;
    if (vm->gcChunked && end - *start > piece) {
        end = *start + piece;
    }
    *scanned = end < count ? end : 0;
    if (end < count) {
        pushGray(vm, object);
    }
    return end;
}

static void blackenObject(VM *vm, Obj *object) {
    vm->gcWork += object->size;
    switch (object->type) {
        case OBJ_STRING: {
            // A view keeps the buffer's owner alive.
            noxMarkObject(vm, (Obj *)((ObjString *)object)->owner);
            break;
        }
        case OBJ_NATIVE: {
            ObjNative *native = (ObjNative *)object;
            noxMarkObject(vm, (Obj *)native->identifier);
            for (int i = 0; i < native->upvalueCount; i++) {
                noxMarkValue(vm, native->upvalues[i]);
            }
            break;
        }
        case OBJ_FUNCTION: {
            ObjFunction *function = (ObjFunction *)object;
            noxMarkObject(vm, (Obj *)function->identifier);
            noxMarkObject(vm, (Obj *)function->module);
            markArray(vm, &function->chunk.constants);
            markArray(vm, &function->chunk.upvalueNames);
            for (int i = 0; i < function->chunk.localCount; i++) {
                noxMarkObject(vm, (Obj *)function->chunk.locals[i].name);
            }
            break;
        }
        case OBJ_UPVALUE: {
            noxMarkValue(vm, ((ObjUpvalue *)object)->closed);
            noxMarkObject(vm, (Obj *)((ObjUpvalue *)object)->fiber);
            break;
        }
        case OBJ_USERDATA:
        case OBJ_RANGE: {
            break;
        }
        case OBJ_ERROR: {
            ObjError *error = (ObjError *)object;
            noxMarkObject(vm, (Obj *)error->kind);
            noxMarkObject(vm, (Obj *)error->message);
            noxMarkValue(vm, error->value);
            for (int i = 0; i < error->frameCount; i++) {
                noxMarkObject(vm, (Obj *)error->frames[i].function);
                noxMarkObject(vm, (Obj *)error->frames[i].native);
            }
            break;
        }
        case OBJ_FIBER: {
            ObjFiber *fiber = (ObjFiber *)object;
            noxMarkObject(vm, (Obj *)fiber->closure);
            noxMarkObject(vm, (Obj *)fiber->caller);
            // The running fiber's state lives in the VM, marked as a root.
            if (fiber == vm->fiber) {
                break;
            }
            // A parked fiber's frames and stack do not change until it runs
            // again; they are gone through as one run, frames first.
            ExecState *state = &fiber->state;
            int frames = state->frameCount;
            int slots = (int)(state->stackTop - state->stack);
            int start;
            int end = nextPiece(vm, object, &fiber->scanned, frames + slots, GC_SCAN_CHUNK, &start);
            if (start == 0) {
                for (ObjUpvalue *upvalue = state->upvalues; upvalue != NULL; upvalue = upvalue->next) {
                    noxMarkObject(vm, (Obj *)upvalue);
                }
            }
            for (int i = start; i < end; i++) {
                if (i < frames) {
                    noxMarkObject(vm, (Obj *)state->frames[i].closure);
                    noxMarkObject(vm, (Obj *)state->frames[i].module);
                } else {
                    noxMarkValue(vm, state->stack[i - frames]);
                }
            }
            vm->gcWork += (size_t)(end - start) * sizeof(Value);
            break;
        }
        case OBJ_LIST: {
            ObjList *list = (ObjList *)object;
            int start;
            int end = nextPiece(vm, object, &list->scanned, list->items.count, GC_SCAN_CHUNK, &start);
            for (int i = start; i < end; i++) {
                noxMarkValue(vm, list->items.values[i]);
            }
            vm->gcWork += (size_t)(end - start) * sizeof(Value);
            break;
        }
        case OBJ_MAP: {
            ObjMap *map = (ObjMap *)object;
            int start;
            int end = nextPiece(vm, object, &map->scanned, map->entryCount, GC_SCAN_CHUNK / 2, &start);
            noxMarkObject(vm, (Obj *)map->parent);
            if (map->kind == MAP_CLASS) {
                ObjClass *klass = (ObjClass *)map;
                noxMarkObject(vm, (Obj *)klass->name);
                noxMarkObject(vm, (Obj *)klass->path);
                noxMarkObject(vm, (Obj *)klass->fields);
                noxMarkObject(vm, (Obj *)klass->init);
                for (int i = 0; i < klass->initializers.count; i++) {
                    noxMarkValue(vm, klass->initializers.values[i]);
                }
            }
            for (int i = start; i < end; i++) {
                noxMarkValue(vm, map->entries[i].key);
                noxMarkValue(vm, map->entries[i].value);
            }
            if (map->entryCount > MAP_INLINE_ENTRIES) {
                vm->gcWork += (size_t)(end - start) * sizeof(MapEntry);
            }
            break;
        }
        case OBJ_CLOSURE: {
            ObjClosure *closure = (ObjClosure *)object;
            noxMarkObject(vm, (Obj *)closure->function);
            for (int i = 0; i < closure->upvalueCount; i++) {
                noxMarkObject(vm, (Obj *)closure->upvalues[i]);
            }
            vm->gcWork += (size_t)closure->upvalueCount * sizeof(ObjUpvalue *);
            break;
        }
    }
}

static int cleanSlots(VM *vm);

static void updateReturnStop(VM *vm) {
    vm->returnStop = vm->runBase > vm->gcCleanFrames ? vm->runBase : vm->gcCleanFrames;
}

void noxStackUnwound(VM *vm) {
    if (vm->exec.frameCount <= vm->gcCleanFrames) {
        vm->gcCleanFrames = vm->exec.frameCount > 0 ? vm->exec.frameCount - 1 : 0;
    }
    // What was marked of the clean part is marked only as far as the clean
    // part now goes: the slots above it may be pushed again, by the host
    // too, before frames that would make them clean again are called.
    int clean = cleanSlots(vm);
    if (vm->gcSlotsMarked > clean) {
        vm->gcSlotsMarked = clean;
    }
    if (vm->gcFramesMarked > vm->gcCleanFrames) {
        vm->gcFramesMarked = vm->gcCleanFrames;
    }
    updateReturnStop(vm);
}

void noxStackSwitched(VM *vm) {
    vm->gcCleanFrames = 0;
    vm->gcFramesMarked = 0;
    vm->gcSlotsMarked = 0;
    updateReturnStop(vm);
}

// How many slots at the bottom of the running stack belong to clean frames.
static int cleanSlots(VM *vm) {
    return vm->gcCleanFrames < vm->exec.frameCount ? (int)(vm->exec.frames[vm->gcCleanFrames].slots - vm->exec.stack) : 0;
}

static bool stackPending(VM *vm) {
    return vm->gcFramesMarked < vm->gcCleanFrames || vm->gcSlotsMarked < cleanSlots(vm);
}

// Marks the next piece of the clean part of the running stack.
static void markStackPiece(VM *vm) {
    int piece = vm->gcChunked ? GC_SCAN_CHUNK : INT_MAX / 2;

    if (vm->gcFramesMarked < vm->gcCleanFrames) {
        int end = vm->gcCleanFrames - vm->gcFramesMarked > piece ? vm->gcFramesMarked + piece : vm->gcCleanFrames;
        for (int i = vm->gcFramesMarked; i < end; i++) {
            noxMarkObject(vm, (Obj *)vm->exec.frames[i].closure);
            noxMarkObject(vm, (Obj *)vm->exec.frames[i].module);
        }
        vm->gcWork += (size_t)(end - vm->gcFramesMarked) * sizeof(CallFrame);
        vm->gcFramesMarked = end;
        return;
    }

    int limit = cleanSlots(vm);
    int end = limit - vm->gcSlotsMarked > piece ? vm->gcSlotsMarked + piece : limit;
    for (int i = vm->gcSlotsMarked; i < end; i++) {
        noxMarkValue(vm, vm->exec.stack[i]);
    }
    vm->gcWork += (size_t)(end - vm->gcSlotsMarked) * sizeof(Value);
    vm->gcSlotsMarked = end;
}

// Works off what waits to be marked until the budget is spent. Returns
// whether nothing is left.
static bool markSome(VM *vm, size_t limit) {
    for (;;) {
        bool pending = stackPending(vm);
        if (vm->grayCount == 0 && !pending) {
            return true;
        }
        if (vm->gcWork >= limit) {
            return false;
        }
        // The stack first: the sooner its clean part is done, the less of
        // it can go to waste by the program returning into it.
        if (pending) {
            markStackPiece(vm);
        } else {
            blackenObject(vm, vm->grayStack[--vm->grayCount]);
        }
    }
}

// Marks the roots. At the start of a cycle nothing of the running stack has
// been marked; later, only what is above its clean frames needs it.
static void markRoots(VM *vm, bool start) {
    if (start) {
        vm->gcCleanFrames = vm->exec.frameCount > 0 ? vm->exec.frameCount - 1 : 0;
        vm->gcFramesMarked = 0;
        vm->gcSlotsMarked = 0;
    }

    int cleanFrames = vm->gcCleanFrames < vm->exec.frameCount ? vm->gcCleanFrames : vm->exec.frameCount;
    int clean = cleanSlots(vm);
    for (Value *slot = vm->exec.stack + clean; slot < vm->exec.stackTop; slot++) {
        noxMarkValue(vm, *slot);
    }
    for (int i = cleanFrames; i < vm->exec.frameCount; i++) {
        noxMarkObject(vm, (Obj *)vm->exec.frames[i].closure);
        noxMarkObject(vm, (Obj *)vm->exec.frames[i].module);
    }
    vm->gcWork += (size_t)(vm->exec.stackTop - vm->exec.stack - clean) * sizeof(Value) + (size_t)(vm->exec.frameCount - cleanFrames) * sizeof(CallFrame);

    // Every frame but the running one waits on a call from now on. If the
    // clean part was done, so is what has just joined it.
    bool framesDone = vm->gcFramesMarked >= cleanFrames;
    bool slotsDone = vm->gcSlotsMarked >= clean;
    vm->gcCleanFrames = vm->exec.frameCount > 0 ? vm->exec.frameCount - 1 : 0;
    if (framesDone) {
        vm->gcFramesMarked = vm->gcCleanFrames;
    }
    if (slotsDone) {
        vm->gcSlotsMarked = cleanSlots(vm);
    }
    updateReturnStop(vm);

    for (ObjUpvalue *upvalue = vm->exec.upvalues; upvalue != NULL; upvalue = upvalue->next) {
        noxMarkObject(vm, (Obj *)upvalue);
    }

    // While a fiber runs, the main state waits in mainState; the fibers
    // waiting in between are reached through the running one's caller.
    if (vm->fiber != NULL) {
        noxMarkObject(vm, (Obj *)vm->fiber);
        markExecState(vm, &vm->mainState);
    }

    for (NoxHandle *handle = vm->handles; handle != NULL; handle = handle->next) {
        noxMarkValue(vm, handle->value);
    }

    for (int i = 0; i < vm->userdataTypeCount; i++) {
        noxMarkObject(vm, (Obj *)vm->userdataTypes[i].fields);
        noxMarkObject(vm, (Obj *)vm->userdataTypes[i].get);
        noxMarkObject(vm, (Obj *)vm->userdataTypes[i].set);
    }

    noxMarkValue(vm, vm->errorValue);
    noxMarkValue(vm, vm->lastError);
    for (int i = 0; i < NOX_ERROR_ROOTS; i++) {
        noxMarkValue(vm, vm->errorRoots[i]);
    }
    markTable(vm, &vm->globals);
    markArray(vm, &vm->globalValues);
    markArray(vm, &vm->globalNames);
    markTable(vm, &vm->modules);
    markTable(vm, &vm->classes);
    for (int i = 0; i < NOX_TYPE_METHODS; i++) {
        noxMarkObject(vm, (Obj *)vm->typeMethods[i]);
    }
    noxMarkCompilerRoots(vm);
}

#ifdef NOX_STRESS_GC
// Checks what the write barrier promises: nothing black refers to anything
// that is not.
static void verifyMarks(VM *vm) {
    vm->gcVerifying = GC_VERIFY_MARKS;
    for (Value *slot = vm->exec.stack; slot < vm->exec.stackTop; slot++) {
        noxMarkValue(vm, *slot);
    }
    for (int i = 0; i < vm->exec.frameCount; i++) {
        noxMarkObject(vm, (Obj *)vm->exec.frames[i].closure);
    }
    for (Obj *object = vm->objects; object != NULL; object = object->next) {
        if (object->mark == GC_BLACK) {
            blackenObject(vm, object);
        }
    }
    vm->gcVerifying = 0;
}

// Checks the whole heap at the end of a cycle, when everything the sweep
// kept was reachable: each object has a known type and the color of the
// living, and every reference from an object or a root, and every string
// of the interned set, is an object of the heap. A dangling reference shows
// up here as soon as the object it points to is freed, not when (or if) a
// program happens to use it.
static void verifyHeap(VM *vm) {
    int count = 0;
    for (Obj *object = vm->objects; object != NULL; object = object->next) {
        count++;
    }
    // A stress build collects on every allocation: checking a big heap
    // every time would make the cost of a test grow with the square of its
    // heap, so a heap of n objects is checked every n / 512th cycle.
    if (++vm->gcHeapTurn < count / 512) {
        return;
    }
    vm->gcHeapTurn = 0;
    Obj **index = (Obj **)malloc(sizeof(Obj *) * (size_t)(count + 1));
    if (index == NULL) {
        return;
    }
    count = 0;
    for (Obj *object = vm->objects; object != NULL; object = object->next) {
        if (object->type > OBJ_ERROR || object->mark != vm->gcWhite) {
            fprintf(stderr, "GC invariant broken: an object kept by the sweep has type %d and color %d.\n", (int)object->type,
                    (int)object->mark);
            abort();
        }
        index[count++] = object;
    }
    qsort(index, (size_t)count, sizeof(Obj *), compareAddresses);
    vm->gcHeapIndex = index;
    vm->gcHeapCount = count;
    vm->gcVerifying = GC_VERIFY_HEAP;

    // The roots: the whole of the running stack, then the rest, with the
    // bookkeeping of the incremental marking left as it was.
    for (Value *slot = vm->exec.stack; slot < vm->exec.stackTop; slot++) {
        noxMarkValue(vm, *slot);
    }
    for (int i = 0; i < vm->exec.frameCount; i++) {
        noxMarkObject(vm, (Obj *)vm->exec.frames[i].closure);
        noxMarkObject(vm, (Obj *)vm->exec.frames[i].module);
    }
    int cleanFrames = vm->gcCleanFrames;
    int framesMarked = vm->gcFramesMarked;
    int slotsMarked = vm->gcSlotsMarked;
    int returnStop = vm->returnStop;
    size_t work = vm->gcWork;
    markRoots(vm, false);
    vm->gcCleanFrames = cleanFrames;
    vm->gcFramesMarked = framesMarked;
    vm->gcSlotsMarked = slotsMarked;
    vm->returnStop = returnStop;

    for (int i = 0; i < count; i++) {
        blackenObject(vm, index[i]);
    }
    vm->gcWork = work;

    for (int i = 0; i < vm->strings.capacity; i++) {
        ObjString *string = noxStringSetAt(&vm->strings, i);
        if (string != NULL) {
            checkInHeap(vm, (Obj *)string, "the set of interned strings");
        }
    }

    vm->gcVerifying = 0;
    vm->gcHeapIndex = NULL;
    vm->gcHeapCount = 0;
    free(index);
}
#endif

// Tries to end the marking. The stacks and the other roots are not guarded
// by the write barrier, so they are marked again here; the phase is over
// only if what that turns up can be worked off before the program runs
// again. Usually that is next to nothing. When it is a lot (a long list that
// has just appeared on the stack, say), it is left to the steps that follow
// and the end is tried again later; the last try takes whatever it takes.
static bool finishMarking(VM *vm, size_t budget) {
    bool last = budget == (size_t)-1 || vm->gcFinishTries >= GC_FINISH_TRIES;
    markRoots(vm, false);

    size_t limit = last ? (size_t)-1 : vm->gcWork + budget;
    vm->gcChunked = !last;
    bool done = markSome(vm, limit);
    vm->gcChunked = true;

    if (!done) {
        vm->gcFinishTries++;
        return false;
    }
    vm->gcFinishTries = 0;

#ifdef NOX_STRESS_GC
    verifyMarks(vm);
#endif

    // From here on the unmarked objects are the old white: dead. Interned
    // strings among them leave the string table as they are freed, and one
    // that is asked for again before that is revived (noxResurrect).
    vm->gcWhite = OTHER_WHITE(vm);
    vm->sweepCursor = &vm->objects;
    vm->gcLive = vm->bytesAllocated;
    vm->gcState = GC_SWEEP;
    noxStackSwitched(vm);  // No frame needs watching until the next cycle.
    return true;
}

// Sweeps until the budget is spent. Returns whether the list is done.
static bool sweepSome(VM *vm, size_t budget) {
    uint8_t dead = OTHER_WHITE(vm);
    Obj **cursor = vm->sweepCursor;

    while (*cursor != NULL && vm->gcWork < budget) {
        Obj *object = *cursor;
        if (object->mark == dead) {
            *cursor = object->next;
            size_t before = vm->bytesAllocated;
            noxFreeObject(vm, object);
            vm->gcLive -= before - vm->bytesAllocated;
            vm->gcWork += GC_SWEEP_FREE_WORK;
        } else {
            object->mark = vm->gcWhite;
            cursor = &object->next;
            vm->gcWork += GC_SWEEP_KEEP_WORK;
        }
    }

    vm->sweepCursor = cursor;
    return *cursor == NULL;
}

// Advances the collection by about [budget] units of work, starting a cycle
// if none is under way. One unit is about one byte of heap looked at.
static void collectStep(VM *vm, size_t budget) {
    if (vm->gcRunning) {
        return;
    }
    vm->gcRunning = true;
    traceBegin(vm);
    vm->gcWork = 0;

    if (vm->gcState == GC_PAUSE) {
#ifdef NOX_GC_TRACE
        vm->gcTrace.cycles++;
#endif
        markRoots(vm, true);
        vm->gcState = GC_MARK;
    }

    if (vm->gcState == GC_MARK) {
        if (markSome(vm, budget)) {
            finishMarking(vm, budget);
        }
    } else if (sweepSome(vm, budget)) {
        // The set of interned strings grew for strings that may all be
        // gone now.
        size_t before = vm->bytesAllocated;
        noxStringSetShrink(vm, &vm->strings);
        vm->gcLive -= before - vm->bytesAllocated;

        // What was alive when marking ended decides when the next cycle
        // starts, not what has been allocated since.
        vm->nextGC = vm->gcLive / 100 * vm->gcPause;
        if (vm->nextGC < NOX_GC_MIN_HEAP) {
            vm->nextGC = NOX_GC_MIN_HEAP;
        }
        vm->gcState = GC_PAUSE;
#ifdef NOX_STRESS_GC
        verifyHeap(vm);
#endif
    }

    traceEnd(vm);
    vm->gcRunning = false;
}

bool noxCollectStep(VM *vm, size_t budget) {
    bool wasCollecting = vm->gcState != GC_PAUSE;
    collectStep(vm, budget);
    return wasCollecting && vm->gcState == GC_PAUSE;
}

// A full collection: everything unreachable right now is freed before this
// returns. A cycle that is under way is finished first, since what it frees
// was decided when it started.
void noxCollectGarbage(VM *vm) {
    if (vm->gcRunning) {
        return;
    }

    while (vm->gcState != GC_PAUSE) {
        collectStep(vm, (size_t)-1);
    }
    do {
        collectStep(vm, (size_t)-1);
    } while (vm->gcState != GC_PAUSE);
}
