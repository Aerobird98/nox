#ifndef nox_common_h
#define nox_common_h

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define UINT8_COUNT  (UINT8_MAX + 1)
#define UINT16_COUNT (UINT16_MAX + 1)

// The value stack and the call-frame stack start small and grow on demand.
#define STACK_INITIAL  256
#define STACK_MAX      (1 << 20)  // Values; exceeding it is a "Stack overflow".
#define FRAMES_INITIAL 16
#define FRAMES_MAX     (1 << 16)  // Nested calls; exceeding it is "Too many callframes".

#define ARRAY_MAX_CAPACITY 8
#define ARRAY_GROW_FACTOR  2
#define TABLE_MAX_LOAD     0.75

#ifdef DEBUG
    #define DEBUG_PRINT_CODE
    #define DEBUG_PRINT_STACK
    #define DEBUG_TRACE_EXECUTION
    #define DEBUG_TRACE_MEMORY
#endif

#endif
