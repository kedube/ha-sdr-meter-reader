/* SPDX-License-Identifier: Apache-2.0
 *
 * There is only one kind of memory here. */
#pragma once
#include <stdlib.h>

#define MALLOC_CAP_SPIRAM 0
#define MALLOC_CAP_DEFAULT 0
#define MALLOC_CAP_INTERNAL 0
#define MALLOC_CAP_8BIT 0

#define heap_caps_malloc(size, caps) malloc(size)
#define heap_caps_calloc(n, size, caps) calloc(n, size)
#define heap_caps_malloc_prefer(size, count, ...) malloc(size)
#define heap_caps_calloc_prefer(n, size, count, ...) calloc(n, size)
#define heap_caps_aligned_alloc(alignment, size, caps) aligned_alloc(alignment, size)
