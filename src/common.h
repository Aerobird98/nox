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

// The value stack and the call-frame stack start small and grow on demand.
#define STACK_INITIAL  256
#define STACK_MAX      (1 << 20)  // Values; exceeding it is a "Stack overflow".
#define FRAMES_INITIAL 16
#define FRAMES_MAX     (1 << 16)  // Nested calls; exceeding it is "Too many nested calls".

#define ARRAY_MAX_CAPACITY 8
#define ARRAY_GROW_FACTOR  2

// The most bytes a string may hold. Lengths are ints, so a longer result
// (from `..` or the string library) is an error instead of an overflow.
#define NOX_MAX_STRING (1 << 30)

// The block the VM keeps back for when the allocator runs dry (see
// memory.c), and the size from which an allocation is checked beforehand
// instead of being left to that block.
#define NOX_MEMORY_RESERVE   (64 * 1024)
#define NOX_LARGE_ALLOCATION (8 * 1024)

// Tells the compiler which way a branch rarely goes.
#if defined(__GNUC__) || defined(__clang__)
    #define NOX_UNLIKELY(condition) __builtin_expect(!!(condition), 0)
#else
    #define NOX_UNLIKELY(condition) (condition)
#endif

// How deeply nested collections are printed before showing `[...]`.
#define NOX_MAX_PRINT_DEPTH 64
#define TABLE_MAX_LOAD      0.75

// A collection cycle starts when the heap reaches nextGC bytes, which is then
// set to GC_PAUSE_PERCENT of the heap the cycle leaves behind (but at least
// GC_MIN_HEAP). While a cycle runs, every GC_STEP_BYTES allocated pay for a
// step of it; GC_STEP_MULTIPLIER is how fast the collector goes relative to
// the allocation, in percent. Work is counted in bytes of heap looked at; an
// object swept counts as a fixed number of them.
#define GC_MIN_HEAP         (1024 * 1024)
#define GC_PAUSE_PERCENT    200
#define GC_STEP_MULTIPLIER  400
#define GC_STEP_BYTES       8192
#define GC_STEP_MAX_BYTES   (8 * GC_STEP_BYTES)
// A list longer than this many items is marked in pieces of this size.
#define GC_SCAN_CHUNK       2048
// How many times the end of marking is put off before it is forced.
#define GC_FINISH_TRIES     8
#define GC_SWEEP_KEEP_WORK  16
#define GC_SWEEP_FREE_WORK  64

#ifdef DEBUG
    #define DEBUG_PRINT_CODE
    #define DEBUG_PRINT_STACK
    #define DEBUG_TRACE_EXECUTION
    #define DEBUG_TRACE_MEMORY
#endif

#endif
