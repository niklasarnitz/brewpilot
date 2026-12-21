#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>

constexpr int U_FLASH = 0;

namespace fake
{
inline bool failBegin = false;
inline bool shortWrite = false;
inline bool failEnd = false;
inline int updateBegun = 0;
inline int updateAborted = 0;
inline int updateEndAttempts = 0;
inline int updateEnded = 0; // How often an image was selected for the next boot.
inline std::function<void()> onUpdateWrite;
inline std::function<void()> onUpdateEnd;
} // namespace fake

struct UpdateClass
{
    bool begin(size_t, int) const
    {
        ++fake::updateBegun;
        return !fake::failBegin;
    }
    size_t write(uint8_t *, size_t size) const
    {
        if (fake::onUpdateWrite)
            fake::onUpdateWrite();
        return fake::shortWrite ? size - 1 : size;
    }
    bool end() const
    {
        if (fake::onUpdateEnd)
            fake::onUpdateEnd();
        ++fake::updateEndAttempts;
        if (fake::failEnd)
            return false;
        ++fake::updateEnded;
        return true;
    }
    void abort() const { ++fake::updateAborted; }
};
inline UpdateClass Update;
