#include <stdlib.h>

#include "memory.h"

void *reallocate(void *pointer, size_t oldSize, size_t newSize)
{
    if (newSize > oldSize)
    {
        // Do nothing.
    }

    if (newSize == 0)
    {
        free(pointer);
        return NULL;
    }

    return realloc(pointer, newSize);
}
