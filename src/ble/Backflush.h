#pragma once

#include <atomic>
#include <stddef.h>
#include <stdint.h>

namespace backflush
{
constexpr uint8_t defaultCount = 5;
constexpr uint8_t minCount = 1, maxCount = 10;
constexpr bool valid(uint32_t count) { return count >= minCount && count <= maxCount; }

enum class Result : uint8_t { Saved, Busy, StorageError, Invalid };

struct Request
{
    uint8_t id, count;
    bool valid, pending;
};

struct Reply
{
    uint8_t version, id, count;
    Result result;
};
static_assert(sizeof(Reply) == 4, "BLE reply must be four bytes");

// One outstanding WRITE per client. Keep the last completed READ visible
// throughout a save; a disconnect can cancel only an unclaimed request.
class Mailbox
{
    std::atomic<Request> queued{Request{}};
    std::atomic<Reply> completed{Reply{1, 0, defaultCount, Result::Saved}};

public:
    void enqueue(const uint8_t *bytes, size_t size)
    {
        const uint8_t id = size >= 2 ? bytes[1] : 0;
        const uint8_t count = size == 3 ? bytes[2] : 0;
        queued.store({id, count, size == 3 && bytes[0] == 1 && id != 0 && valid(count), true});
    }

    void disconnect() { queued.store({}); }
    Request take() { return queued.exchange({}); }
    void publish(Reply reply) { completed.store(reply); }
    Reply read() const { return completed.load(); }
};
} // namespace backflush
