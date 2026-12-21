#include "LanCommands.h"
#include <atomic>

namespace lan
{
namespace
{
enum class Slot { Idle, Pending, Claimed, Ready };
std::atomic<Slot> slot{Slot::Idle};
std::atomic<bool> enabled{false};
protocol::Request inbox;
protocol::Reply outbox;
uint32_t sessionToken;
}

void enableCommands(bool available)
{
    enabled = available;
    if (!available)
        dropPending();
}

bool submit(uint32_t token, const protocol::Request &request)
{
    const auto status = slot.load();
    if (!enabled || status == Slot::Pending || status == Slot::Claimed)
        return false;
    // A Ready slot can hold an unclaimed reply to a request whose HTTP wait expired.
    sessionToken = token;
    inbox = request;
    slot = Slot::Pending;
    return true;
}

bool receive(protocol::Reply &reply)
{
    if (slot != Slot::Ready)
        return false;
    reply = outbox;
    slot = Slot::Idle;
    return true;
}

void dropPending()
{
    auto pending = Slot::Pending;
    slot.compare_exchange_strong(pending, Slot::Idle);
}

void processCommands(protocol::Machine machine)
{
    auto pending = Slot::Pending;
    if (!enabled || !slot.compare_exchange_strong(pending, Slot::Claimed))
        return;
    static protocol::Session session;
    if (protocol::token(inbox) == 0)
        outbox = protocol::observe(machine, inbox);
    else
    {
        if (session.token != sessionToken)
            session = {sessionToken, 0};
        outbox = protocol::execute(machine, session, inbox);
    }
    slot = Slot::Ready; // Only now may the HTTP task read the reply or replace this slot.
}
}
