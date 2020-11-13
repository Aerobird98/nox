#ifndef nox_common_h
#define nox_common_h

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <stdarg.h>

#define UINT8_COUNT (UINT8_MAX + 1)
#define FRAMES_MAX 64
#define STACK_MAX (FRAMES_MAX * UINT8_COUNT)
#define ARRAY_MAX_CAPACITY 8
#define TABLE_MAX_LOAD 0.75

#endif
