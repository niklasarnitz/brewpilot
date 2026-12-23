#include "StateMachineFixture.h"
#include "protocol/Machine.h"
#include "storage/Diagnostics.h"
#include <esp_random.h>
#include <vector>

extern scale::SearchResults scaleResults;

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
        bytes::put(out, version);
        bytes::put(out, uint8_t(op));
        bytes::put(out, session.token);
        bytes::put(out, ++id);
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
        return bytes::get<uint32_t>(in);
    }
};

Bytes words(std::initializer_list<uint32_t> fields)
{
    Bytes bytes(fields.size() * 4);
    auto *out = bytes.data();
    for (auto field : fields)
        bytes::put(out, field);
    return bytes;
}

void wireCleaning()
{
    Client client;
    auto &volumes = client.f.volumes;
    const auto state = [&] { return client.call(Op::Settings)[26]; }; // Empty names, after the four length bytes.
    constexpr char golden[] =
#include "../cleaning-edit.hex"
        ;
    Request request;
    request.size = (sizeof(golden) - 1) / 2;
    for (size_t i = 0; i < request.size; ++i)
        request.bytes[i] = std::stoi(std::string(golden + i * 2, 2), nullptr, 16);
    require(client.send(request).bytes[headerSize] == uint8_t(Result::Ok) && volumes.cleaning.settings().cycles == 255,
            "app's masked cleaning command reaches firmware with the full cycle count");
    client.id = 1;
    auto edit = words({0, 321, 0, 0});
    edit.insert(edit.begin(), 0);
    client.call(Op::SetCleaning, edit, Result::Invalid);
    edit[0] = 0x12;
    client.call(Op::SetCleaning, edit, Result::Invalid);
    edit[0] = 2;
    client.call(Op::SetCleaning, edit);
    require(state() == 0 && volumes.cleaning.settings().pauseMs == 321 && volumes.cleaning.settings().cycles == 255,
            "a second partial edit preserves the first edit and ignores unselected values");

    const auto saved = testBlobs.at("CLEANING");
    auto repair = words({7654, 28, 21, 9});
    repair.insert(repair.begin(), 1);
    testFailReadKey = "CLEANING";
    volumes.setup();
    require(state() == 2, "inaccessible cleaning settings have a separate wire state");
    client.call(Op::SetCleaning, edit, Result::Storage);
    client.call(Op::RepairCleaning, repair, Result::Storage);
    require(testBlobs.at("CLEANING") == saved, "commands cannot clobber unread siblings");

    testFailReadKey.clear();
    testBlobs.at("CLEANING")[0] = 91;
    volumes.setup();
    require(state() == 1, "a known-invalid cleaning record is visible to the app");
    client.call(Op::SetCleaning, edit, Result::Storage);
    repair[0] = 0;
    client.call(Op::RepairCleaning, repair, Result::Invalid);
    repair[0] = 1;
    client.busy = true;
    client.call(Op::RepairCleaning, repair, Result::Busy);
    client.busy = false;
    client.call(Op::RepairCleaning, repair);
    require(state() == 0 && volumes.cleaning.settings().pumpMs == 7654 && volumes.cleaning.settings().reminderEvery == 9,
            "confirmed replacement repairs the setting and restores reliable readback");
}

void wireSettings(Client &client)
{
    auto &control = client.f.volumes.scale;
    auto &dose = client.f.volumes.dose;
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
    client.call(Op::SetTargets, words({client.revision(), 182, 0, 1001, 355}), Result::Invalid);
    client.call(Op::SetTargets, words({client.revision(), 182, 0, 71, 355}));
    const auto weights = client.call(Op::Settings);
    const auto *weightTargets = weights.data() + 6;
    require(weights[4] == uint8_t(DoseMode::BrewByWeight) && bytes::get<uint32_t>(weightTargets) == 182 && bytes::get<uint32_t>(weightTargets) == 0,
            "current Settings exposes real active weights with independently unset targets");
    require(client.f.volumes.programming.claim(ProgrammingTarget::TEA), "reserve keypad learning");
    client.call(Op::SetTargets, words({client.revision(), 180, 0, 0, 0}), Result::Busy);
    client.f.volumes.programming.release(ProgrammingTarget::TEA);
    reportScale(control, {scale::Link::Ready, 0, millis()});
    require(control.begin(1, Event::LEFT_SINGLE_ESPRESSO, millis(), ScaleControl::WeightDose{360, 0}), "reserve the scale for tare");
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
    mode = words({client.revision()});
    mode.insert(mode.end(), {2, 1});
    client.call(Op::SetMode, mode);
    client.call(Op::SetTargets, words({client.revision(), 3021, 0, 9131, 45}));
    const auto latest = client.call(Op::Settings);
    const auto *targets = latest.data() + 6;
    require(initial[4] == 0 && latest[4] == 2 && bytes::get<uint32_t>(targets) == 3021 &&
                latest[24] == name.size() - 1 && std::equal(name.begin() + 1, name.end(), latest.begin() + 25),
            "timed settings carry the milliseconds and preserve UTF-8 names across a mode change");
    client.call(Op::SetName, {2});
    client.call(Op::SetTea, words({1313}));
    require(client.f.volumes.tea.duration() == 1313, "tea settings reach the machine");
    client.busy = true;
    client.call(Op::SetTea, words({3000}), Result::Busy);
    client.call(Op::SetTargets, words({client.revision(), 2, 3, 4, 5}), Result::Busy);
    client.busy = false;
    client.call(Op::SetTea, words({0}), Result::Invalid);
    testFailWrite = true;
    client.call(Op::SetTea, words({3000}), Result::Storage);
    testFailWrite = false;
    client.call(Op::SetScale, {1, 2, 3, 44, 55, 66, 0, uint8_t(scale::Driver::Acaia)});
    const auto assigned = client.call(Op::Settings);
    require(Bytes(assigned.end() - 49, assigned.end() - 40) == Bytes{1, 1, 2, 3, 44, 55, 66, 0, uint8_t(scale::Driver::Acaia)} &&
                Bytes(assigned.end() - 40, assigned.end()) == Bytes(40),
            "settings read back only the committed BLE scale identity, and no weights for doses never weighed");
    dose.queueLearnedTarget(Preset::LeftDouble, 2497, {2500, 420, 16000});
    require(dose.persistLearnedTarget() == CommandResult::Ok, "teach the second dose 42 g");
    const auto taught = client.call(Op::Settings);
    require(Bytes(taught.end() - 40, taught.end() - 20) ==
                Bytes{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xc4, 9, 0, 0, 0xa4, 1, 0x80, 0x3e, 0, 0},
            "settings carry the amount, weight and flow each dose was taught with");
    client.call(Op::SetScale);
    require(client.call(Op::ScaleAssignments) == Bytes{0, 0}, "an empty assignment removes the scale");
    client.call(Op::SetScale, {1, 2, 3, 44, 55, 66, 0, uint8_t(scale::Driver::Acaia)});

    scaleResults = {{{{{{6, 5, 4, 3, 2, 1}, 1, scale::Driver::Bookoo}, {'B', 'O', 'O'}}}}, 1};
    require(client.call(Op::SearchScales) == Bytes{1, 6, 5, 4, 3, 2, 1, 1, uint8_t(scale::Driver::Bookoo), 3, 'B', 'O', 'O'},
            "a search lists identities that can be sent back as an assignment");
    client.call(Op::SearchScales, {1}, Result::Invalid);
    client.busy = true;
    client.call(Op::SearchScales, {}, Result::Busy);
    client.busy = false;
    auto sessionless = client.packet(Op::SearchScales);
    std::fill_n(sessionless.bytes.begin() + 2, 4, uint8_t(0));
    protocol::Session none;
    require(execute({client.f.volumes, client.f.handler, client.f.history, client.f.preferences, false}, none, sessionless)
                    .bytes[headerSize] == uint8_t(Result::Stale),
            "a request without a session cannot start the radio");
    client.f.volumes.scale.endSearch();

    client.call(Op::ScaleActivity, {0}, Result::Invalid);
    for (const Bytes &invalid : {Bytes{1, 0}, Bytes{4, 0, 0}, Bytes{1, 181, 0}})
        client.call(Op::Teach, invalid, Result::Invalid);
    client.call(Op(20), {1, 1}, Result::Invalid); // Flow meter calibration, up to protocol 4.
    client.busy = true;
    client.call(Op::Teach, {1, 0, 0}, Result::Busy);
    client.busy = false;
    require(client.call(Op::ScaleActivity).size() == 14, "workflow activity has a fixed shape");
    client.call(Op::Teach, {1, 0, 0});
    client.call(Op::Teach, {3, 0, 0});
    require(client.call(Op::ScaleActivity)[1] == 0, "disarm releases an open teaching session");

    testFailOpen = true;
    dose.load();
    testFailOpen = false;
    require(client.call(Op::Settings)[5] == 2 && initial[5] == 0,
            "temporary loss and loaded settings have distinct wire states");
    mode = words({client.revision()});
    mode.insert(mode.end(), {0, 1});
    client.call(Op::SetMode, mode, Result::Storage);
    client.call(Op::Teach, {2, 181, 0}, Result::Storage);
    auto repair = words({client.revision()});
    repair.insert(repair.end(), {0, 1});
    const auto values = words({9, 0, 99, 0});
    repair.insert(repair.end(), values.begin(), values.end());
    repair.insert(repair.end(), {0, 2, 'O', 'K', 0, 0});
    client.call(Op::RepairDoses, repair, Result::Storage);
    testBlobs["DOSE_CFG"] = {7};
    dose.load();
    require(client.call(Op::Settings)[5] == 1, "an unreadable snapshot offers confirmed repair");
    client.call(Op::RepairDoses, repair, Result::Stale);
    const auto corruptRevision = words({client.revision()});
    std::copy(corruptRevision.begin(), corruptRevision.end(), repair.begin());
    client.call(Op::SetTargets, words({client.revision(), 2, 3, 4, 5}), Result::Storage);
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
    partial.resize(22);
    partial.push_back(33);
    partial.insert(partial.end(), 33, 'X');
    partial.insert(partial.end(), 3, 0);
    client.call(Op::RepairDoses, partial, Result::Invalid);
    partial = repair;
    partial.push_back(0);
    client.call(Op::RepairDoses, partial, Result::Invalid);
    client.call(Op::RepairDoses, repair);
    require(dose.settings().targets == DoseValues{9, 0, 99, 0} && client.call(Op::Settings)[5] == 0,
            "complete confirmed repair replaces the unreadable snapshot");
    const auto oldIntent = client.revision();
    client.call(Op::SetTargets, words({oldIntent, 57, 0, 32, 0}));
    client.call(Op::SetTargets, words({oldIntent, 70, 0, 103, 0}), Result::Stale);
    client.call(Op::SetTargets, words({client.revision(), 57, 0, 32, 0}));
}

void doseConfirmationsAfterReboot()
{
    Client before;
    before.f.volumes.setup();
    require(before.f.volumes.dose.setTarget(Preset(0), DoseMode::Volumetric, 57, false) == CommandResult::Ok, "store the first non-default target");
    const auto oldRevision = before.revision();
    auto switchMode = words({oldRevision});
    switchMode.insert(switchMode.end(), {2, 1});
    const auto replaceTargets = words({oldRevision, 81, 0, 73, 0});
    require(before.f.volumes.dose.setTarget(Preset(0), DoseMode::Volumetric, 92, false) == CommandResult::Ok, "another writer changes the target before reboot");
    const auto savedStorage = testStorage;
    const auto savedBlobs = testBlobs;
    Client reboot;
    testStorage = savedStorage;
    testBlobs = savedBlobs;
    reboot.f.volumes.setup();
    reboot.session.token = 0x89abcdef;
    reboot.call(Op::SetMode, switchMode, Result::Stale);
    reboot.call(Op::SetTargets, replaceTargets, Result::Stale);
    const auto &dose = reboot.f.volumes.dose.settings();
    require(dose.mode == DoseMode::Volumetric && dose.targets[0] == 92 && testBlobs == savedBlobs,
            "repacking old confirmations with the new token must not overwrite the rebooted settings");
    reboot.call(Op::SetTargets, words({reboot.revision(), 71, 0, 15, 0}));
    require(dose.targets == DoseValues{71, 0, 15, 0}, "a fresh revision in the new session remains writable");
}

void wireScaleAssignments(Client &client)
{
    const Bytes primary{1, 2, 3, 44, 55, 66, 0, 0};
    const Bytes secondary{7, 8, 9, 11, 22, 33, 1, 1};
    auto dual = primary;
    dual.push_back(1);
    dual.insert(dual.end(), secondary.begin(), secondary.end());
    auto single = primary;
    single.push_back(0);
    Bytes secondaryEdit{1, 7, 8, 9, 11, 22, 33, 1, 1};
    auto readback = single;
    readback.insert(readback.begin(), 1);
    require(client.call(Op::ScaleAssignments) == readback, "read the primary and absent secondary");
    auto invalid = single;
    invalid.back() = 1;
    client.call(Op::SetScale, invalid, Result::Invalid);
    invalid = dual;
    invalid[8] = 0;
    client.call(Op::SetScale, invalid, Result::Invalid);
    auto duplicate = dual;
    std::copy(primary.begin(), primary.end(), duplicate.begin() + 9);
    client.call(Op::SetScale, duplicate, Result::Invalid);
    client.call(Op::SetSecondaryScale, {1}, Result::Invalid);
    client.call(Op::SetSecondaryScale, {1, 7}, Result::Invalid);
    if constexpr (groupCount == 2)
    {
        secondaryEdit[0] = 0;
        client.call(Op::SetSecondaryScale, secondaryEdit, Result::Invalid);
        secondaryEdit[0] = 1;
        client.call(Op::SetScale, dual);
        auto changedPrimary = primary;
        changedPrimary[2] = 123;
        client.call(Op::SetScale, changedPrimary);
        dual[2] = 123;
        dual.insert(dual.begin(), 1);
        require(client.call(Op::ScaleAssignments) == dual, "primary-only writes retain the committed secondary");
        MachineSettings reboot{client.f.preferences};
        reboot.setup();
        require(reboot.scale.secondaryIdentity() && reboot.scale.secondaryIdentity()->address[0] == 7,
                "dual assignment persists across restart");

        secondaryEdit[1] = 6;
        client.call(Op::SetSecondaryScale, secondaryEdit);
        dual[10] = 6;
        require(client.call(Op::ScaleAssignments) == dual, "group 2 edit preserves the newer primary");
        client.call(Op::SetSecondaryScale, {0});
        changedPrimary.insert(changedPrimary.begin(), 1);
        changedPrimary.push_back(0);
        require(client.call(Op::ScaleAssignments) == changedPrimary, "group 2 removal preserves the newer primary");
    }
    else
    {
        client.call(Op::SetScale, dual, Result::Invalid);
        client.call(Op::SetSecondaryScale, secondaryEdit, Result::Invalid);
        client.call(Op::SetSecondaryScale, {0}, Result::Invalid);
    }
    client.call(Op::SetScale, single);
    require(client.call(Op::ScaleAssignments) == readback, "explicit clear restores one shared scale");
}

uint64_t namespaceOf(const Bytes &page)
{
    const auto *in = page.data();
    return bytes::get<uint64_t>(in);
}

void wireQueries(Client &client)
{
    client.f.history.load(client.f.preferences);
    auto empty = client.call(Op::History, {0});
    const auto historyNamespace = namespaceOf(empty);
    require(historyNamespace && empty.size() == 10 && empty[8] == 5 && empty[9] == 0,
            "empty history has a durable namespace and advances the physical cursor by five slots");
    empty = client.call(Op::History, {18});
    require(empty.size() == 10 && empty[8] == 20, "final history page ends at capacity");
    client.call(Op::History, {20}, Result::Invalid);
    Bytes live(17);
    live[0] = 1;
    empty = client.call(Op::Live, live);
    require(namespaceOf(empty) == historyNamespace && Bytes(empty.begin() + 8, empty.end()) == Bytes(25),
            "no stable ID means no live data in the current namespace");
    live[0] = 255;
    client.call(Op::Live, live, Result::Invalid);
    live[0] = 1;
    live[9] = 1;
    client.call(Op::Live, live, Result::Invalid);
    live[9] = 0;
    client.f.tick(Event::CONTINUOUS);
    auto page = client.call(Op::Live, live);
    const auto *in = page.data() + 8;
    const auto stable = bytes::get<uint64_t>(in);
    require(stable > UINT32_MAX && page.size() == 47 && page[16] == 1 && page[25] == 1 && page[46] == 0x80,
            "live baseline includes a stable ID and an unknown weight");
    for (unsigned i = 0; i < 133; ++i)
        client.f.tick(Event::NONE, Event::NONE, false, 250);
    page = client.call(Op::Live, live);
    require(page.size() == 229 && page[17] == 6 && page[25] == 134,
            "bounded page reports overwritten prefix and exclusive end");
    live[1] = 99;
    client.call(Op::Live, live, Result::Stale);
    client.f.tick(Event::CONTINUOUS);
    page = client.call(Op::History, {0});
    in = page.data() + 40;
    require(page.size() == 48 && namespaceOf(page) == historyNamespace && bytes::get<uint64_t>(in) == stable,
            "summary and live window share the durable ID");
    auto *expectedId = live.data() + 1;
    bytes::put(expectedId, stable);
    require(client.call(Op::Live, live)[16] == 0, "the finished window remains readable with its own ID");
    testFailReadKey = "SHOT04";
    client.f.history.load(client.f.preferences);
    testFailReadKey.clear();
    page = client.call(Op::History, {0});
    require(page.size() == 48 && page[9] == 1, "unreadable slots do not hide readable summaries");

    auto reminder = words({0, 0, 0, 1});
    reminder.insert(reminder.begin(), 8);
    client.call(Op::SetCleaning, reminder);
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

void namespaceRecovery()
{
    constexpr auto key = "SHOT_NAMESPACE";
    constexpr auto marker = "SHOT_NS_SEEN";
    using diagnostics::Code;
    auto &journal = diagnostics::journal;
    constexpr uint32_t context = 1u << unsigned(diagnostics::Setting::ShotNamespace);
    Client client;
    auto &f = client.f;
    Bytes live(17);
    live[0] = 1;
    testRandomZero = true;
    f.history.load(f.preferences);
    testRandomZero = false;
    require(!testBlobs.count(key) && client.call(Op::History, {0}, Result::Storage).empty(),
            "zero from the generator must not become a stored or published namespace");
    f.tick(Event::NONE, Event::NONE, false, 4999);
    require(!testBlobs.count(key), "an early idle tick does not retry the namespace");
    f.history.load(f.preferences);
    require(!testBlobs.count(key), "reloading history does not bypass the namespace backoff");
    testFailWriteKey = key;
    f.tick(Event::NONE, Event::NONE, false, 1);
    f.tick(Event::CONTINUOUS);
    require(f.state.groupOne.open() && f.handler.liveShot(1).id() != 0 && !testBlobs.count(key),
            "a failed namespace write blocks sync, not extraction or local IDs");
    require(client.call(Op::History, {0}, Result::Storage).empty() && client.call(Op::Live, live, Result::Storage).empty(),
            "both sync operations fail without issuing an unconfirmed namespace");
    testFailWriteKey.clear();
    testFailOpen = true;
    f.tick(Event::CONTINUOUS, Event::NONE, false, 5200);
    testFailOpen = false;
    testFailAckKey = key;
    f.tick(Event::NONE, Event::NONE, false, 5100);
    require(testBlobs.count(key) && f.history.storageFault() && (journal.activeContexts(Code::SettingsWrite) & context) &&
                client.call(Op::History, {0}, Result::Storage).empty(),
            "a write that lost its acknowledgment remains unpublished");
    const auto savedNamespace = testBlobs.at(key);
    testFailAckKey = marker;
    f.tick(Event::NONE, Event::NONE, false, 5100);
    require(testStorage.count(marker) && testBlobs.at(key) == savedNamespace &&
                client.call(Op::History, {0}, Result::Storage).empty(),
            "the first-use marker must also be confirmed before publishing the existing namespace");
    testFailAckKey.clear();
    f.tick(Event::NONE, Event::NONE, false, 5100);
    const auto beforeErase = namespaceOf(client.call(Op::History, {0}));
    require(beforeErase && namespaceOf(client.call(Op::Live, live)) == beforeErase &&
                !f.history.storageFault() && !(journal.activeContexts(Code::SettingsWrite) & context),
            "idle readback confirms the same namespace for live and history");
    ShotHistory reboot;
    reboot.load(f.preferences);
    require(reboot.historyNamespace() == beforeErase, "normal reboot retains the namespace");
    testStorage[marker] = 2;
    ShotHistory invalidMarker;
    invalidMarker.load(f.preferences);
    require(!invalidMarker.historyNamespace() && testStorage.at(marker) == 2 && testBlobs.at(key) == savedNamespace,
            "an invalid marker must remain untouched and block publication");
    testStorage[marker] = 1;
    testBlobs[marker] = "wrong type";
    ShotHistory corruptMarker;
    corruptMarker.load(f.preferences);
    require(!corruptMarker.historyNamespace() && (journal.activeContexts(Code::SettingsUnreadable) & context) &&
                testBlobs.at(marker) == "wrong type" && testBlobs.at(key) == savedNamespace,
            "a marker stored with the wrong type is corrupt and must not be replaced");
    testBlobs.erase(marker);
    testFailReadKey = marker;
    ShotHistory unreadableMarker;
    unreadableMarker.load(f.preferences);
    require(!unreadableMarker.historyNamespace() && (journal.activeContexts(Code::SettingsWrite) & context) &&
                testStorage.at(marker) == 1 && testBlobs.at(key) == savedNamespace,
            "a failed marker read blocks publication without replacing the marker or namespace");
    testFailReadKey.clear();
    testBlobs[key] = std::string(8, '\0');
    ShotHistory invalidValue;
    invalidValue.load(f.preferences);
    require(!invalidValue.historyNamespace() && testBlobs.at(key) == std::string(8, '\0'),
            "a stored zero is damage and must not trigger a replacement");
    testBlobs[key] = "short";
    ShotHistory shortValue;
    shortValue.load(f.preferences);
    require(!shortValue.historyNamespace() && (journal.activeContexts(Code::SettingsUnreadable) & context) &&
                testBlobs.at(key) == "short", "a truncated namespace is corrupt and must not be replaced");
    testBlobs[key] = savedNamespace;
    testFailReadKey = key;
    ShotHistory unreadable;
    unreadable.load(f.preferences);
    require(!unreadable.historyNamespace() && unreadable.storageFault() &&
                (journal.activeContexts(Code::SettingsWrite) & context),
            "namespace access failure is retryable, not evidence of corruption");
    testMillis += 5100;
    unreadable.save(f.preferences);
    require(!unreadable.historyNamespace() && testStorage.at(marker) == 1 && testBlobs.at(key) == savedNamespace,
            "a failed retry preserves the existing namespace and marker");
    testFailReadKey.clear();
    testMillis += 5100;
    unreadable.save(f.preferences);
    require(unreadable.historyNamespace() == beforeErase && !unreadable.storageFault() &&
                !(journal.activeContexts(Code::SettingsWrite) & context),
            "the next idle retry republishes the original namespace and clears the access fault");
    testStorage.clear();
    testBlobs.clear();
    journal.setBoot(0);
    ShotHistory erased;
    erased.load(f.preferences);
    require(erased.historyNamespace() && erased.historyNamespace() != beforeErase && erased.startShot() == 0x100000001,
            "full erase changes the namespace even when the first durable ID is reused");
    require(!(journal.activeContexts(Code::SettingsUnreadable) & context), "confirmed storage clears the namespace fault");
}

void partialShotMetadataLoss()
{
    constexpr auto key = "SHOT_NAMESPACE";
    constexpr auto marker = "SHOT_NS_SEEN";
    Client initial;
    auto &f = initial.f;
    f.history.load(f.preferences);
    const auto historyNamespace = namespaceOf(initial.call(Op::History, {0}));
    f.tick(Event::CONTINUOUS);
    const auto shot = f.handler.liveShot(1).id();
    f.tick(Event::CONTINUOUS, Event::NONE, false, 5200);
    const auto storage = testStorage;
    const auto blobs = testBlobs;
    for (const auto *unavailable : {marker, key})
    {
        testStorage.clear();
        testBlobs.clear();
        testFailReadKey = unavailable;
        ShotHistory reboot;
        reboot.load(f.preferences);
        require(!reboot.startShot() && reboot.storageFault() && !testStorage.count("SHOT_EPOCH") &&
                    !testBlobs.count(key),
                "an unavailable namespace read cannot establish that an empty-looking epoch is safe to reserve");
        testFailReadKey.clear();
    }
    // The live ID may already have been synced, whether or not a summary survived.
    for (unsigned evidence : {0u, 1u, 2u})
    {
        testStorage = storage;
        testBlobs = blobs;
        testStorage.erase("SHOT_EPOCH");
        testStorage.erase("SHOT_EPOCH_SEEN");
        if (evidence != 0) testStorage.erase(marker);
        if (evidence != 1) { testStorage.erase(key); testBlobs.erase(key); }
        if (evidence != 2) { testStorage.erase("SHOT01"); testBlobs.erase("SHOT01"); }
        ShotHistory reboot;
        reboot.load(f.preferences);
        require(!reboot.startShot() && reboot.storageFault() && !testStorage.count("SHOT_EPOCH"),
                "a surviving namespace marker, value, or durable summary prevents epoch reuse");
        if (evidence == 1)
        {
            testMillis += 5000;
            testFailOpen = true;
            reboot.save(f.preferences);
            testFailOpen = false;
            require(reboot.historyNamespace() == historyNamespace && !reboot.startShot(),
                    "a failed epoch retry leaves previously confirmed sync readable");
        }
    }
    for (const auto *keyWithZero : {"SHOT_EPOCH", "SHOT_EPOCH_SEEN"})
    {
        testStorage = {{keyWithZero, 0}};
        testBlobs.clear();
        ShotHistory reboot;
        reboot.load(f.preferences);
        require(!reboot.startShot() && reboot.storageFault() && !testBlobs.count(key),
                "an explicit zero epoch or surviving first-use marker is not blank storage");
    }
    Client reboot;
    testStorage = storage;
    testBlobs = blobs;
    testStorage.erase(key);
    testBlobs.erase(key);
    reboot.f.history.load(reboot.f.preferences);
    require(reboot.f.history.entries().records[1].id == shot && reboot.f.history.storageFault() && !testBlobs.count(key),
            "namespace loss must not relabel readable legacy summaries");
    reboot.call(Op::History, {0}, Result::Storage);
    Bytes live(17);
    live[0] = 1;
    reboot.call(Op::Live, live, Result::Storage);
    reboot.f.tick(Event::CONTINUOUS);
    require(reboot.f.state.groupOne.open() && reboot.f.handler.liveShot(1).id() > shot,
            "lost namespace never blocks dispensing or healthy epoch reservations");
    reboot.f.tick(Event::CONTINUOUS, Event::NONE, false, 5200);
    testStorage[key] = storage.at(key);
    testBlobs[key] = blobs.at(key);
    reboot.f.tick(Event::NONE, Event::NONE, false, 5100);
    require(namespaceOf(reboot.call(Op::History, {0})) == historyNamespace,
            "only restoring the original namespace re-enables sync after loss");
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
        request.bytes[0] = 1;
        require(status(client.send(request)) == Result::Invalid, "malformed envelope rejected before dispatch");
    }
    request.bytes[0] = version;
    request.bytes[6] = 0;
    require(status(client.send(request)) == Result::Invalid, "zero request ID is reserved");
    for (auto op : {Op::Settings, Op::Health, Op::Counters, Op::Diagnostics, Op::History, Op::Live, Op::SetMode,
                    Op::SetTargets, Op::SetCleaning, Op::SetScale, Op::SetTea, Op::ResetCounters, Op::RepairDoses,
                    Op::ClearDiagnostics, Op::ScaleAssignments, Op::RepairCleaning, Op(255)})
        client.call(op, {1, 2, 3}, Result::Invalid);
    client.call(Op::SetSecondaryScale, {0}, Result::Invalid); // No primary yet.
    wireSettings(client);
    wireScaleAssignments(client);
    wireQueries(client);
    wireCleaning();
    doseConfirmationsAfterReboot();
    namespaceRecovery();
    partialShotMetadataLoss();
}
