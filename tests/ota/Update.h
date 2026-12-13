#pragma once

#include <cstddef>
#include <cstdint>

constexpr int U_FLASH = 0;
constexpr uint8_t UPDATE_ERROR_MD5 = 9;

struct UpdateClass
{
    bool begin(size_t, int) { return true; }
    bool setMD5(const char *) { return true; }
    size_t write(uint8_t *, size_t size) { return size; }
    bool end() { return true; }
    void abort() {}
    uint8_t getError() { return 0; }
} inline Update;
