#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdlib>

constexpr uint32_t MALLOC_CAP_8BIT = 1;
namespace fake { inline bool heapExhausted = false; }
inline void *heap_caps_malloc(size_t size, uint32_t) { return fake::heapExhausted ? nullptr : std::malloc(size); }
inline void heap_caps_free(void *block) { std::free(block); }
