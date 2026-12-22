#pragma once

#include <cstdint>

// The wait before failed storage work is tried again.
class RetryDelay
{
    int64_t dueAt = -1; // esp_timer microseconds; negative while nothing waits.

public:
    static constexpr int64_t interval = 5'000'000;
    void start(int64_t delay = interval);
    void clear();
    bool pending() const;
    bool due() const;
};
