#pragma once

#include <cstdint>

inline bool testRandomZero;

inline uint32_t esp_random()
{
    static uint32_t next = 0x10203040;
    return testRandomZero ? 0 : next++;
}
