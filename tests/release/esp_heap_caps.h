#pragma once

#include <cstddef>

constexpr int MALLOC_CAP_8BIT = 1;
namespace fake
{
inline size_t freeHeap = 100 * 1024;
inline size_t largestBlock = 50 * 1024;
}
inline size_t heap_caps_get_free_size(int) { return fake::freeHeap; }
inline size_t heap_caps_get_largest_free_block(int) { return fake::largestBlock; }
