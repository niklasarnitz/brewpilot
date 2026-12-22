#include "protocol/Published.h"

#include <mutex>

namespace
{
std::mutex lock;
Published latest;
bool available = false;
}

void publishSnapshot(const Published &published)
{
    std::lock_guard guard(lock);
    latest = published;
    available = true;
}

bool latestSnapshot(Published &published)
{
    std::lock_guard guard(lock);
    published = latest;
    return available;
}
