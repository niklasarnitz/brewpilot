#include "StateMachineFixture.h"
#include "protocol/Machine.h"
#include "storage/Diagnostics.h"
#include <vector>

namespace
{
using namespace protocol;
using Bytes = std::vector<uint8_t>;
using Op = Operation;

struct Client
{
    StateMachineFixture f;
    Session session{0x12345678, 0};
    uint32_t id = 0;
    bool busy = false;

    Reply send(const Request &request)
    {
        return execute({f.volumes, f.handler, f.history, f.preferences, busy}, session, request);
    }

    Request packet(Op op, const Bytes &payload = {})
    {
        Request request;
        auto *out = request.bytes.data();
        shots::put(out, version);
        shots::put(out, uint8_t(op));
        shots::put(out, session.token);
        shots::put(out, ++id);
        std::copy(payload.begin(), payload.end(), out);
        request.size = headerSize + payload.size();
        return request;
    }

    Bytes call(Op op, const Bytes &payload = {}, Result expected = Result::Ok)
    {
        const auto request = packet(op, payload);
        const auto reply = send(request);
        require(std::equal(request.bytes.begin(), request.bytes.begin() + headerSize, reply.bytes.begin()),
                "reply echoes the request header");
        if (reply.bytes[headerSize] != uint8_t(expected))
            throw std::runtime_error("operation " + std::to_string(unsigned(op)) + ", request " + std::to_string(id) +
                                     ": expected result " + std::to_string(unsigned(expected)) + ", got " +
                                     std::to_string(reply.bytes[headerSize]));
        return {reply.bytes.begin() + headerSize + 1, reply.bytes.begin() + reply.size};
    }

    uint32_t revision()
    {
        const auto data = call(Op::Settings);
        const auto *in = data.data();
        return shots::get<uint32_t>(in);
    }
};

Bytes words(std::initializer_list<uint32_t> fields)
{
    Bytes bytes(fields.size() * 4);
    auto *out = bytes.data();
    for (auto field : fields)
        shots::put(out, field);
    return bytes;
}

void wireSettings(Client &client)
{
    auto &control = client.f.volumes.scale;
    const auto initial = client.call(Op::Settings);
    auto mode = words({client.revision()});
    mode.insert(mode.end(), {1, 0});
    client.call(Op::SetMode, mode, Result::Invalid);
    mode.back() = 1;
    client.busy = true;
    client.call(Op::SetMode, mode, Result::Busy);
    client.busy = false;
    client.call(Op::SetMode, mode);
    client.call(Op::SetMode, mode, Result::Stale);
    client.call(Op::SetTargets, words({control.doseIntent(), 182, 0, 1001, 355}), Result::Invalid);
    client.call(Op::SetTargets, words({control.doseIntent(), 182, 0, 71, 355}));
    const auto weights = control.status();
    require(weights[0] == 2 && weights[3] == 1 && weights[6] == 182 && weights[8] == 0,
            "v2 exposes real active weights with independently unset targets");
    require(client.f.volumes.programming.claim(ProgrammingTarget::TEA), "reserve keypad learning");
    client.call(Op::SetTargets, words({client.revision(), 180, 0, 0, 0}), Result::Busy);
    client.f.volumes.programming.release(ProgrammingTarget::TEA);
    control.update({scale::Link::Ready, 0, millis()});
    require(control.begin(1, Event::LEFT_SINGLE_ESPRESSO, millis()), "reserve the scale for tare");
    client.call(Op::SetTargets, words({client.revision(), 180, 0, 0, 0}), Result::Busy);
    control.release(1);
    for (const Bytes &invalid : {Bytes{}, Bytes{4, 'X'}, Bytes{0, 0}, Bytes{0, 0x7f}, Bytes{0, 0xc0, 0x80},
                                Bytes{0, 0xc3}, Bytes{0, 0xe0, 0x9f, 0xbf}, Bytes{0, 0xed, 0xa0, 0x80},
                                Bytes{0, 0xf0, 0x8f, 0xbf, 0xbf}, Bytes{0, 0xf4, 0x90, 0x80, 0x80},
                                Bytes{0, 0xe2, 'X', 0x80}, Bytes{0, 0xf5, 0x80, 0x80, 0x80}})
        client.call(Op::SetName, invalid, Result::Invalid);
    client.call(Op::SetName, Bytes(34, 0x61), Result::Invalid);
    client.call(Op::SetName, {2, 0xe0, 0xa0, 0x80, 0xed, 0x9f, 0xbf, 0xf4, 0x8f, 0xbf, 0xbf});
    const Bytes name{2, 'C', 'a', 'f', 0xc3, 0xa9, 0xe2, 0x98, 0x95, 0xf0, 0x9f, 0x8d, 0xb5};
    client.call(Op::SetName, name);
    mode = words({control.doseIntent()});
    mode.insert(mode.end(), {2, 1});
    client.call(Op::SetMode, mode);
    client.call(Op::SetTargets, words({control.doseIntent(), 3021, 0, 9131, 45}));
    const auto latest = client.call(Op::Settings);
    const auto *targets = latest.data() + 6;
    require(initial[4] == 0 && latest[4] == 2 && shots::get<uint32_t>(targets) == 3021 &&
                latest[24] == name.size() - 1 && std::equal(name.begin() + 1, name.end(), latest.begin() + 25),
            "timed settings carry the milliseconds and preserve UTF-8 names across a mode change");
    client.call(Op::SetName, {2});
    client.call(Op::SetCleaning, words({7888, 432, 13, 22}));
    client.call(Op::SetTea, words({1313}));
    require(client.f.volumes.cleaning().cycles == 13 && client.f.volumes.getTeaWaterSetting() == 1313,
            "full cleaning and tea settings reach the machine");
    client.busy = true;
    client.call(Op::SetTea, words({3000}), Result::Busy);
    client.call(Op::SetTargets, words({control.doseIntent(), 2, 3, 4, 5}), Result::Busy);
    client.busy = false;
    client.call(Op::SetTea, words({0}), Result::Invalid);
    testFailWrite = true;
    client.call(Op::SetTea, words({3000}), Result::Storage);
    testFailWrite = false;
    client.call(Op::SetScale, {1, 2, 3, 44, 55, 66, 0, uint8_t(scale::Driver::Acaia)});
    const auto assigned = client.call(Op::Settings);
    require(Bytes(assigned.end() - 9, assigned.end()) == Bytes{1, 1, 2, 3, 44, 55, 66, 0, uint8_t(scale::Driver::Acaia)},
            "settings read back only the committed BLE scale identity");

    testBlobs["DOSE_CFG"] = {7};
    control.load(client.f.preferences);
    client.call(Op::SetTargets, words({control.doseIntent(), 2, 3, 4, 5}), Result::Storage);
    auto repair = words({control.doseIntent()});
    repair.insert(repair.end(), {0, 1});
    const auto values = words({9, 0, 99, 0});
    repair.insert(repair.end(), values.begin(), values.end());
    repair.insert(repair.end(), {0, 2, 'O', 'K', 0, 0});
    auto partial = repair;
    partial[5] = 0;
    client.call(Op::RepairDoses, partial, Result::Invalid);
    partial[5] = 1;
    partial[0] ^= 1;
    client.call(Op::RepairDoses, partial, Result::Stale);
    partial = repair;
    partial.resize(22);
    partial.insert(partial.end(), {3, 'X', 'Y', 'Z'});
    client.call(Op::RepairDoses, partial, Result::Invalid);
    partial = repair;
    partial.resize(26);
    partial.back() = 1;
    client.call(Op::RepairDoses, partial, Result::Invalid);
    partial.back() = 0;
    partial[23] = 0;
    partial[24] = 0;
    partial[25] = 4;
    client.call(Op::RepairDoses, partial, Result::Invalid);
    partial = repair;
    partial[24] = 0;
    client.call(Op::RepairDoses, partial, Result::Invalid);
    partial = repair;
    partial.push_back(0);
    client.call(Op::RepairDoses, partial, Result::Invalid);
    client.call(Op::RepairDoses, repair);
    require(control.doseSettings().targets == DoseValues{9, 0, 99, 0} && !client.f.volumes.doseStorageFault(),
            "complete confirmed repair replaces the unreadable snapshot");
    const auto oldIntent = control.doseIntent();
    client.call(Op::SetTargets, words({oldIntent, 57, 0, 32, 0}));
    client.call(Op::SetTargets, words({oldIntent, 70, 0, 103, 0}), Result::Stale);
    client.call(Op::SetTargets, words({client.revision(), 57, 0, 32, 0}));
}

void wireQueries(Client &client)
{
    client.f.history.load(client.f.preferences);
    require(client.call(Op::History, {0}) == Bytes{6, 0}, "empty history advances the physical cursor");
    require(client.call(Op::History, {18}) == Bytes{20, 0}, "final history page ends at capacity");
    client.call(Op::History, {20}, Result::Invalid);
    Bytes live(17);
    live[0] = 1;
    require(client.call(Op::Live, live) == Bytes(25), "no stable ID means no live data");
    live[0] = 255;
    client.call(Op::Live, live, Result::Invalid);
    live[0] = 1;
    live[9] = 1;
    client.call(Op::Live, live, Result::Invalid);
    live[9] = 0;
    client.f.tick(Event::CONTINUOUS);
    auto page = client.call(Op::Live, live);
    const auto *in = page.data();
    const auto stable = shots::get<uint64_t>(in);
    require(stable > UINT32_MAX && page.size() == 39 && page[8] == 1 && page[17] == 1 && page[38] == 0x80,
            "live baseline includes a stable ID and an unknown weight");
    for (unsigned i = 0; i < 133; ++i)
        client.f.tick(Event::NONE, Event::NONE, false, 250);
    page = client.call(Op::Live, live);
    require(page.size() == 221 && page[9] == 6 && page[17] == 134,
            "bounded page reports overwritten prefix and exclusive end");
    live[1] = 99;
    client.call(Op::Live, live, Result::Stale);
    client.f.tick(Event::CONTINUOUS);
    page = client.call(Op::History, {0});
    in = page.data() + 32;
    require(page.size() == 40 && shots::get<uint64_t>(in) == stable,
            "summary and live window share the durable ID");
    auto *expectedId = live.data() + 1;
    shots::put(expectedId, stable);
    require(client.call(Op::Live, live)[8] == 0, "the finished window remains readable with its own ID");
    testFailReadKey = "SHOT04";
    client.f.history.load(client.f.preferences);
    testFailReadKey.clear();
    page = client.call(Op::History, {0});
    require(page.size() == 40 && page[1] == 1, "unreadable slots do not hide readable summaries");

    client.call(Op::SetCleaning, words({7888, 432, 13, 1}));
    const auto stats = client.call(Op::Counters);
    require(stats.size() == 218 && stats[1 + 5 * 8] == 1 && stats.back() == 1,
            "completed extraction reaches the group counter and the cleaning warning mask");
    for (const auto &reset : {Bytes{0, 1, 5, 1}, Bytes{1, 0, 0, 1}, Bytes{2, 1, 0, 1},
                             Bytes{3, 1, 0, 1}, Bytes{4, 0, 0, 1}})
        client.call(Op::ResetCounters, reset);
    client.call(Op::ResetCounters, {0, 0, 5, 1}, Result::Invalid);
    for (const auto &reset : {Bytes{0, 1, 255, 1}, Bytes{1, 1, 0, 1}, Bytes{1, 0, 255, 1}, Bytes{2, 0, 0, 1},
                             Bytes{2, 1, 1, 1}, Bytes{3, 0, 0, 1}, Bytes{3, 1, 1, 1}, Bytes{4, 1, 0, 1},
                             Bytes{4, 0, 1, 1}})
        client.call(Op::ResetCounters, reset, Result::Invalid);
    client.call(Op::ResetCounters, {4, 0, 0, 0}, Result::Invalid);
    client.busy = true;
    client.call(Op::ResetCounters, {4, 0, 0, 1}, Result::Busy);
    client.call(Op::ClearDiagnostics, {1}, Result::Busy);
    client.busy = false;
    client.f.save();
    testBlobs.at("USAGE").resize(7);
    client.f.handler.usageCounters().load(client.f.preferences);
    for (const auto &reset : {Bytes{0, 1, 5, 1}, Bytes{1, 0, 0, 1}, Bytes{2, 1, 0, 1}, Bytes{3, 1, 0, 1}})
        client.call(Op::ResetCounters, reset, Result::Storage);
    client.call(Op::ResetCounters, {4, 0, 0, 1});
    client.call(Op::ClearDiagnostics, {0}, Result::Invalid);
    client.call(Op::ClearDiagnostics, {1});
    require(client.call(Op::Diagnostics, {0, 0}) == Bytes{0}, "cleared log still returns a readable empty page");
    diagnostics::journal.record(diagnostics::Code::BoilerFill, 0, -7);
    require(client.call(Op::Diagnostics, {0, 0}).size() > 22 && client.call(Op::Diagnostics, {1, 0}).size() > 16,
            "events and aggregates both remain accessible");
    client.call(Op::Diagnostics, {1, 255}, Result::Invalid);
    client.call(Op::Diagnostics, {0, 255}, Result::Invalid);
    client.call(Op::Diagnostics, {2, 0}, Result::Invalid);
}
} // namespace

void machineProtocol()
{
    Client client;
    const auto status = [](const Reply &reply) { return Result(reply.bytes[headerSize]); };
    auto request = client.packet(Op::Settings);
    require(status(client.send(request)) == Result::Ok && status(client.send(request)) == Result::Duplicate,
            "a request ID executes once per ingress session");
    client.call(Op::Health);
    require(status(client.send(request)) == Result::Stale, "an older request cannot execute after a newer one");
    request = client.packet(Op::Settings);
    request.bytes[2] ^= 1;
    require(status(client.send(request)) == Result::Stale, "a token from a different session cannot execute");
    client.session.token = 0;
    require(status(client.send(request)) == Result::Stale, "an unopened session cannot execute");
    client.session.token = 0x12345678;
    for (auto size : {size_t{0}, requestLimit + 1, headerSize})
    {
        request.size = size;
        request.bytes[0] = 2;
        require(status(client.send(request)) == Result::Invalid, "malformed envelope rejected before dispatch");
    }
    request.bytes[0] = 1;
    request.bytes[6] = 0;
    require(status(client.send(request)) == Result::Invalid, "zero request ID is reserved");
    for (auto op : {Op::Settings, Op::Health, Op::Counters, Op::Diagnostics, Op::History, Op::Live, Op::SetMode,
                    Op::SetTargets, Op::SetCleaning, Op::SetScale, Op::SetTea, Op::ResetCounters, Op::RepairDoses,
                    Op::ClearDiagnostics, Op(255)})
        client.call(op, {1, 2, 3}, Result::Invalid);
    wireSettings(client);
    wireQueries(client);
}
