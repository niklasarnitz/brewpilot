#pragma once

#include <cstddef>

inline void esp_fill_random(void *buffer, size_t size)
{
    static unsigned char next = 0;
    auto *bytes = static_cast<unsigned char *>(buffer);
    for (size_t i = 0; i < size; ++i)
        bytes[i] = ++next;
}
