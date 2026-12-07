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
#define FRAMES_MAX     (1 << 16)  // Nested calls; exceeding it is "Too many callframes".

#define ARRAY_MAX_CAPACITY 8
#define ARRAY_GROW_FACTOR  2

// The most bytes a string may hold. Lengths are ints, so a longer result
// (from `..` or the string library) is an error instead of an overflow.
#define NOX_MAX_STRING (1 << 30)

// How deeply nested collections are printed before showing `[...]`.
#define NOX_MAX_PRINT_DEPTH 64
#define TABLE_MAX_LOAD      0.75

// The collector runs when the heap reaches nextGC bytes, which is then set to
// GC_HEAP_GROW_FACTOR times the live heap (but at least GC_MIN_HEAP).
#define GC_MIN_HEAP         (1024 * 1024)
#define GC_HEAP_GROW_FACTOR 2

#ifdef DEBUG
    #define DEBUG_PRINT_CODE
    #define DEBUG_PRINT_STACK
    #define DEBUG_TRACE_EXECUTION
    #define DEBUG_TRACE_MEMORY
#endif

#endif
