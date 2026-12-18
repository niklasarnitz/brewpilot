#pragma once

#include <cstddef>
#include <cstdint>

constexpr int U_FLASH = 0;
constexpr uint8_t UPDATE_ERROR_MD5 = 9;

namespace fake
{
inline int updateEnded = 0; // How often an image was selected for the next boot.
} // namespace fake

struct UpdateClass
{
    bool begin(size_t, int) const { return true; }
    bool setMD5(const char *) const { return true; }
    size_t write(uint8_t *, size_t size) const { return size; }
    bool end() const
    {
        ++fake::updateEnded;
        return true;
    }
    void abort() const {}
    uint8_t getError() const { return 0; }
};
inline UpdateClass Update;
