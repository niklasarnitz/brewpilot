#pragma once

#include <stdint.h>
#include <type_traits>

// Little-endian integers, as stored in flash and sent over BLE and LAN.
namespace bytes
{
template <typename T> void put(uint8_t *&out, T value)
{
    using Bits = std::make_unsigned_t<T>;
    for (unsigned i = 0; i < sizeof(T); ++i)
        *out++ = uint8_t(Bits(value) >> (8 * i));
}

template <typename T> T get(const uint8_t *&in)
{
    std::make_unsigned_t<T> value = 0;
    for (unsigned i = 0; i < sizeof(T); ++i)
        value |= std::make_unsigned_t<T>(*in++) << (8 * i);
    return T(value);
}
} // namespace bytes
