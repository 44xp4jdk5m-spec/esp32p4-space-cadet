#pragma once
#include <stdlib.h>
#define MALLOC_CAP_SPIRAM 0x1
#define MALLOC_CAP_8BIT   0x2
static inline void *heap_caps_malloc(size_t n, int caps)
{
    (void)caps;
    return malloc(n);
}
