#pragma once

#include "protocol/Machine.h"

namespace lan
{
// The network task enables admission only while HTTPS is listening.
void enableCommands(bool available);
// One HTTP task produces requests and consumes replies. A claimed request may finish after cancellation.
bool submit(uint32_t session, const protocol::Request &request);
bool receive(protocol::Reply &reply);
void dropPending();
// Machine task only. Never waits for the network task.
void processCommands(protocol::Machine machine);
}
