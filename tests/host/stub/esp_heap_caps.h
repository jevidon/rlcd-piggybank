#pragma once
#include <stdlib.h>
#include <stddef.h>
#define MALLOC_CAP_SPIRAM 0
#define MALLOC_CAP_8BIT 0
#define MALLOC_CAP_DEFAULT 0
#define MALLOC_CAP_INTERNAL 0
#define heap_caps_malloc(n, c) malloc(n)
#define heap_caps_calloc(a, b, c) calloc(a, b)
#define heap_caps_realloc(p, n, c) realloc(p, n)
#define heap_caps_malloc_prefer(n, k, ...) malloc(n)
static inline size_t heap_caps_get_free_size(int c) { (void)c; return 0; }
