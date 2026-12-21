#include "protocol/Machine.h"
#include "ble/Shots.h"

namespace protocol
{
uint32_t token(const Request &request)
{
    const auto *in = request.bytes.data() + 2;
    return shots::get<uint32_t>(in);
}

Reply hello(uint32_t session)
{
    Request request;
    auto *out = request.bytes.data() + 2;
    shots::put(out, session);
    return replyTo(request, Result::Ok);
}

Reply replyTo(const Request &request, Result result)
{
    Reply reply;
    std::copy_n(request.bytes.begin(), headerSize, reply.bytes.begin());
    reply.bytes[0] = version;
    reply.bytes[headerSize] = uint8_t(result);
    reply.size = headerSize + 1;
    return reply;
}
} // namespace protocol
