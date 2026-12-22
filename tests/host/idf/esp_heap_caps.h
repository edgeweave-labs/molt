#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#define MALLOC_CAP_INTERNAL 1
#define MALLOC_CAP_8BIT 2
static inline void* heap_caps_malloc(size_t size, uint32_t caps) { (void)caps; return malloc(size); }
static inline void heap_caps_free(void* p) { free(p); }
static inline size_t heap_caps_get_free_size(uint32_t caps) { (void)caps; return 0; }
static inline size_t heap_caps_get_largest_free_block(uint32_t caps) { (void)caps; return 0; }
