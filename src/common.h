#ifndef nox_common_h
#define nox_common_h

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct NoxVM VM;

#define UINT8_COUNT  (UINT8_MAX + 1)
#define UINT16_COUNT (UINT16_MAX + 1)

/* Build options: the limits and starting sizes below can be set when the
   library is compiled (make NOX_FLAGS="-DNOX_STACK_MAX=4096"), for a host
   with little memory or one that wants more room. docs/building.md lists
   them; the checks after them refuse values the VM cannot work with. */

// The value stack and the call-frame stack start small and grow on demand.
// The frame counts are powers of two, since the frame stack grows by
// doubling.
#ifndef NOX_STACK_INITIAL
    #define NOX_STACK_INITIAL 256
#endif
#ifndef NOX_STACK_MAX
    #define NOX_STACK_MAX (1 << 20)  // Values; exceeding it is a "Stack overflow".
#endif
#ifndef NOX_FRAMES_INITIAL
    #define NOX_FRAMES_INITIAL 16
#endif
#ifndef NOX_FRAMES_MAX
    #define NOX_FRAMES_MAX (1 << 16)  // Nested calls; exceeding it is "Too many nested calls".
#endif

// How deeply C and the VM may call each other (native -> nox_call -> ...).
#ifndef NOX_MAX_NATIVE_DEPTH
    #define NOX_MAX_NATIVE_DEPTH 200
#endif

// How many try blocks and defers can be open at once. As many as calls, so
// that a function with one of them can call itself as deep as any other.
#ifndef NOX_MAX_TRY
    #define NOX_MAX_TRY (1 << 16)
#endif

// A list of items of one type, which grows as they are added (see ADD in
// memory.h). One that is all zeros is empty.
#define LIST(Type)    \
    struct {          \
        int count;    \
        int capacity; \
        Type *values; \
    }
#define LIST_MIN_CAPACITY 8
#define LIST_GROW_FACTOR  2

// The most bytes a string may hold. Lengths are ints, so a longer result
// (from `..` or the string library) is an error instead of an overflow.
#ifndef NOX_MAX_STRING
    #define NOX_MAX_STRING (1 << 30)
#endif

// The block the VM keeps back for when the allocator runs dry (see
// memory.c), and the size from which an allocation is checked beforehand
// instead of being left to that block.
#ifndef NOX_MEMORY_RESERVE
    #define NOX_MEMORY_RESERVE (64 * 1024)
#endif
#define NOX_LARGE_ALLOCATION (8 * 1024)

// Small allocations (objects, short strings, small arrays) are served from
// pools the VM carves out of larger blocks of the host's allocator (see
// memory.c). 0 sends every allocation to the host's allocator, which is what
// a memory checker needs to see each of them: the address sanitizer turns
// the pools off by itself.
#ifndef NOX_POOL
    #if defined(__SANITIZE_ADDRESS__)
        #define NOX_POOL 0
    #elif defined(__has_feature)
        #if __has_feature(address_sanitizer)
            #define NOX_POOL 0
        #else
            #define NOX_POOL 1
        #endif
    #else
        #define NOX_POOL 1
    #endif
#endif
// The largest pooled allocation, the step between pooled sizes, the size
// of a page (a power of two) and of the blocks of pages taken from the
// host's allocator, which the reserve must cover.
#define NOX_POOL_MAX   256
#define NOX_POOL_STEP  16
#define NOX_POOL_PAGE  1024
#define NOX_POOL_BLOCK (16 * 1024)

// Internal invariants: conditions that hold whatever a script or a host
// does, so a failure is a bug in Nox. They are checked in the builds that
// test Nox (-DNOX_ASSERTS: make sanitize, stress, msan, fuzz and the debug
// build) and cost nothing elsewhere. A failure prints where it was and
// aborts.
#ifdef NOX_ASSERTS
    #if defined(__GNUC__) || defined(__clang__)
__attribute__((noreturn))
    #endif
void noxAssertFailed(const char *condition, const char *file, int line);
    #define NOX_ASSERT(condition) ((condition) ? (void)0 : noxAssertFailed(#condition, __FILE__, __LINE__))
#else
    #define NOX_ASSERT(condition) ((void)0)
#endif

// 1 turns off what the compiler does to make code faster without changing
// what it does: folding constants (`1 + 2` -> 3) and fusing instructions
// (OP_ADD_CONST). The differential tests run scripts both ways and compare
// (make differential).
#ifndef NOX_NO_OPTIMIZE
    #define NOX_NO_OPTIMIZE 0
#endif

// Tells the compiler which way a branch rarely goes.
#if defined(__GNUC__) || defined(__clang__)
    #define NOX_UNLIKELY(condition) __builtin_expect(!!(condition), 0)
#else
    #define NOX_UNLIKELY(condition) (condition)
#endif

// Keeps a function that needs much of the C stack out of the frames of the
// functions that call it, for where those call each other in a circle.
#if defined(__GNUC__) || defined(__clang__)
    #define NOX_NOINLINE __attribute__((noinline))
#elif defined(_MSC_VER)
    #define NOX_NOINLINE __declspec(noinline)
#else
    #define NOX_NOINLINE
#endif

// How deeply nested collections are printed before showing `[...]`.
#ifndef NOX_MAX_PRINT_DEPTH
    #define NOX_MAX_PRINT_DEPTH 64
#endif
// How full a hash table (map.c, stringset.c) may get.
#define HASH_MAX_LOAD 0.75

// The longest dotted name `import` takes: "folder.folder.name".
#define NOX_MAX_MODULE_NAME 255

// A collection cycle starts when the heap reaches nextGC bytes, which is then
// set to NOX_GC_PAUSE of the heap the cycle leaves behind (but at least
// NOX_GC_MIN_HEAP). While a cycle runs, every GC_STEP_BYTES allocated pay for a
// step of it; NOX_GC_STEP_MULTIPLIER is how fast the collector goes relative to
// the allocation, in percent. Work is counted in bytes of heap looked at; an
// object swept counts as a fixed number of them. The pause and the
// multiplier are only where a VM starts: nox_gc_tune changes them as it runs.
#ifndef NOX_GC_MIN_HEAP
    #define NOX_GC_MIN_HEAP (1024 * 1024)
#endif
#ifndef NOX_GC_PAUSE
    #define NOX_GC_PAUSE 200
#endif
#ifndef NOX_GC_STEP_MULTIPLIER
    #define NOX_GC_STEP_MULTIPLIER 400
#endif
#define GC_STEP_BYTES     8192
#define GC_STEP_MAX_BYTES (8 * GC_STEP_BYTES)
// A list longer than this many items is marked in pieces of this size.
#define GC_SCAN_CHUNK 2048
// How many times the end of marking is put off before it is forced.
#define GC_FINISH_TRIES    8
#define GC_SWEEP_KEEP_WORK 16
#define GC_SWEEP_FREE_WORK 64

#if NOX_STACK_INITIAL < 64 || NOX_STACK_MAX < NOX_STACK_INITIAL
    #error "NOX_STACK_INITIAL must be at least 64 and NOX_STACK_MAX no less than it."
#endif
#if NOX_FRAMES_INITIAL < 4 || (NOX_FRAMES_INITIAL & (NOX_FRAMES_INITIAL - 1)) != 0
    #error "NOX_FRAMES_INITIAL must be a power of two, at least 4."
#endif
#if NOX_FRAMES_MAX < NOX_FRAMES_INITIAL || (NOX_FRAMES_MAX & (NOX_FRAMES_MAX - 1)) != 0
    #error "NOX_FRAMES_MAX must be a power of two, no less than NOX_FRAMES_INITIAL."
#endif
#if NOX_MAX_NATIVE_DEPTH < 1 || NOX_MAX_TRY < 1 || NOX_MAX_PRINT_DEPTH < 1
    #error "NOX_MAX_NATIVE_DEPTH, NOX_MAX_TRY and NOX_MAX_PRINT_DEPTH must be at least 1."
#endif
#if NOX_MAX_STRING < 1 || NOX_MAX_STRING > (1 << 30)
    #error "NOX_MAX_STRING must be between 1 and 1 << 30."
#endif
#if NOX_MEMORY_RESERVE < 2 * NOX_LARGE_ALLOCATION
    #error "NOX_MEMORY_RESERVE must be at least twice NOX_LARGE_ALLOCATION (16 KB)."
#endif
#if NOX_GC_MIN_HEAP < 1 || NOX_GC_PAUSE < 100 || NOX_GC_STEP_MULTIPLIER < 100
    #error "NOX_GC_MIN_HEAP must be at least 1, NOX_GC_PAUSE and NOX_GC_STEP_MULTIPLIER at least 100."
#endif

#ifdef DEBUG
    #define DEBUG_PRINT_CODE
    #define DEBUG_PRINT_STACK
    #define DEBUG_TRACE_EXECUTION
    #define DEBUG_TRACE_MEMORY
#endif

#endif
