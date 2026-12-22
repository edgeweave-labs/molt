#pragma once
#define WORD_ALIGNED_ATTR __attribute__((aligned(4)))
#define FORCE_INLINE_ATTR static inline __attribute__((always_inline))
#define IDF_DEPRECATED(reason) __attribute__((deprecated(reason)))
