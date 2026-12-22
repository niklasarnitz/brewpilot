#include "protocol/Machine.h"

#include "Health.h"
#include "ble/ScaleClient.h"
#include "state/StateHandler.h"
#include "storage/Diagnostics.h"
#include <algorithm>
#include <string_view>

namespace protocol
{
namespace
{
constexpr size_t replyHeader = headerSize + 1;
constexpr size_t textLimit = 48;
static_assert(Result(DoseControl::Ok) == Result::Ok && Result(DoseControl::Busy) == Result::Busy &&
              Result(DoseControl::StorageError) == Result::Storage && Result(DoseControl::Invalid) == Result::Invalid);

struct Writer
{
    Reply &reply;

    template <typename T> void put(T value)
    {
        auto *out = reply.bytes.data() + reply.size;
        shots::put(out, value);
        reply.size += sizeof(value);
    }

    void text(std::string_view value)
    {
        value = value.substr(0, textLimit);
        put(uint8_t(value.size()));
        for (const char c : value)
            put(uint8_t(c));
    }
};

uint32_t word(const Request &request, size_t offset)
{
    const auto *in = request.bytes.data() + offset;
    return shots::get<uint32_t>(in);
}

bool installed(unsigned group) { return group >= unsigned(firstGroup) && group < firstGroup + groupCount; }

uint32_t doseRevision(const DoseControl &dose, uint32_t sessionToken)
{
    // An ingress session has a fresh token, even when a reboot repeats the RAM revision.
    return sessionToken ^ dose.editRevision();
}

constexpr size_t identitySize = 8;

void putIdentity(Writer out, const scale::Identity &identity)
{
    for (const auto byte : identity.address)
        out.put(byte);
    out.put(identity.addressType);
    out.put(uint8_t(identity.driver));
}

void putIdentity(Writer out, const std::optional<scale::Identity> &identity)
{
    out.put(uint8_t(identity.has_value()));
    if (identity) putIdentity(out, *identity);
}

scale::Identity getIdentity(const uint8_t *data)
{
    scale::Identity identity{};
    std::copy_n(data, identity.address.size(), identity.address.begin());
    identity.addressType = data[6];
    identity.driver = scale::Driver(data[7]);
    return identity;
}

void settings(const VolumetricsHelper &volumes, uint32_t revision, Writer out)
{
    static_assert(replyHeader + 6 + sizeof(DoseValues) + sizeof(DoseSettings::names) + 4 + 1 + 5 * 4 + 9 <= replyLimit);
    const auto &dose = volumes.dose;
    const auto &doses = dose.settings();
    out.put(revision);
    out.put(uint8_t(doses.mode));
    out.put(uint8_t(dose.storageState()));
    for (const auto value : doses.targets)
        out.put(value);
    for (const auto &name : doses.names)
        out.text({name.data(), size_t(std::find(name.begin(), name.end(), '\0') - name.begin())});
    out.put(uint8_t(volumes.cleaningStorage()));
    for (const auto field : cleaning::fields)
        out.put(volumes.cleaning().*field);
    out.put(volumes.getTeaWaterSetting());
    putIdentity(out, volumes.scale.scaleIdentity());
}

void health(Writer out)
{
    static_assert(replyHeader + 3 * (1 + textLimit) + 28 + 2 + 13 + 9 + 2 * 16 <= replyLimit);
    const auto data = diagnostics::health();
    out.text(data.firmware);
    out.text(data.hardware);
    out.text(data.machine);
    for (const auto value : {data.uptimeSeconds, data.boot, data.freeHeap, data.minimumHeap, uint32_t(data.resetReason),
                             data.loopWorkUs, data.maxLoopWorkUs})
        out.put(value);
    out.put(data.wifiRssi);
    out.put(uint8_t(data.storageStatsAvailable));
    for (const auto value : {data.nvsUsed, data.nvsFree, data.nvsTotal})
        out.put(uint32_t(value));
    out.put(uint8_t(data.probe.sampled));
    out.put(int32_t(data.probe.status));
    out.put(int32_t(data.probe.raw));
    for (const auto &flow : data.flow)
    {
        out.put(flow.at);
        out.put(flow.count);
        out.put(flow.lastAt);
    }
}

void counters(StateHandler &state, Writer out)
{
    static_assert(replyHeader + 2 + sizeof(usage::Totals) <= replyLimit);
    const auto cleaning = state.cleaningStatus();
    out.put(uint8_t(cleaning.countsReliable));
    const auto &totals = state.usageCounters().values();
    for (const auto &group : totals.groups)
        for (const auto value : group)
            out.put(value);
    for (const auto value : totals.machine)
        out.put(value);
    for (const auto value : totals.sinceCleaning)
        out.put(value);
    out.put(uint8_t(unsigned(cleaning.reminder[0]) | (unsigned(cleaning.reminder[1]) << 1) |
                    (unsigned(cleaning.concurrentBrewing) << 2)));
}

void stamp(const diagnostics::Stamp &stamp, Writer out)
{
    out.put(stamp.boot);
    out.put(stamp.uptimeSeconds);
    out.put(stamp.unixSeconds);
}

Result diagnostic(unsigned kind, unsigned index, Writer out)
{
    const auto &log = diagnostics::journal.entries();
    if (kind == 0 && index < log.events.size())
    {
        out.put(uint8_t(log.size));
        if (index < log.size)
        {
            const auto &event = log.events[index];
            stamp(event.at, out);
            out.put(event.measurement);
            out.put(uint8_t(event.code));
            out.put(event.context);
            out.put(uint8_t(event.source));
            out.put(uint8_t(event.severity));
            const auto end = std::find(std::begin(event.firmware), std::end(event.firmware), '\0');
            out.text({event.firmware, size_t(end - event.firmware)});
        }
        return Result::Ok;
    }
    if (kind != 1 || index >= unsigned(diagnostics::Code::Count))
        return Result::Invalid;
    const auto &total = log.totals[index];
    out.put(total.count);
    out.put(diagnostics::journal.activeContexts(diagnostics::Code(index)));
    stamp(total.first, out);
    stamp(total.last, out);
    return Result::Ok;
}

Result history(const ShotHistory &history, unsigned slot, Writer out)
{
    constexpr unsigned perPage = 5;
    static_assert(replyHeader + 8 + 2 + perPage * sizeof(shots::StoredBytes) <= replyLimit);
    if (slot >= shots::capacity)
        return Result::Invalid;
    if (!history.historyNamespace())
        return Result::Storage;
    const auto end = std::min(slot + perPage, shots::capacity);
    out.put(history.historyNamespace());
    out.put(uint8_t(end));
    out.put(uint8_t(history.storageFault()));
    for (; slot < end; ++slot)
    {
        const auto &record = history.entries().records[slot];
        if (record.seq)
            for (const auto byte : shots::encodeStored(record))
                out.put(byte);
    }
    return Result::Ok;
}

Result live(const Machine &machine, unsigned group, shots::Id expected, uint64_t next, Writer out)
{
    constexpr unsigned perPage = 14;
    static_assert(replyHeader + 8 + 25 + perPage * (8 + 4 + 2) <= replyLimit);
    if (!installed(group))
        return Result::Invalid;
    if (!machine.history.historyNamespace())
        return Result::Storage;
    const auto &shot = machine.state.liveShot(group);
    if (expected && expected != shot.id())
        return Result::Stale;
    const auto end = shot.id() ? shot.nextIndex() : 0;
    const auto first = shot.id() ? shot.firstIndex() : 0;
    if (next > end)
        return Result::Invalid;
    const auto from = std::max(next, first);
    out.put(machine.history.historyNamespace());
    out.put(shot.id());
    out.put(uint8_t(shot.id() && shot.active()));
    out.put(from);
    out.put(end);
    for (auto index = from; index < from + std::min<uint64_t>(end - from, perPage); ++index)
    {
        const auto &sample = shot.at(index);
        out.put(sample.elapsedMs);
        out.put(sample.pulses);
        out.put(sample.weight);
    }
    return Result::Ok;
}

Result reset(usage::Counters &counts, unsigned scope, unsigned group, unsigned index)
{
    if (scope == 0 && installed(group) && index < unsigned(usage::Group::Count))
        return counts.reset(group, usage::Group(index)) ? Result::Ok : Result::Storage;
    if (scope == 1 && !group && index < unsigned(usage::Machine::Count))
        return counts.reset(usage::Machine(index)) ? Result::Ok : Result::Storage;
    if (scope == 2 && installed(group) && !index)
        return counts.resetGroup(group) ? Result::Ok : Result::Storage;
    if (scope == 3 && installed(group) && !index)
        return counts.resetCleaning(group) ? Result::Ok : Result::Storage;
    if (scope == 4 && !group && !index)
    {
        counts.resetAll();
        return Result::Ok;
    }
    return Result::Invalid;
}

Result setTargets(const Machine &machine, const uint8_t *in, size_t size, uint32_t revision)
{
    auto &dose = machine.settings.dose;
    if (size != 20)
        return Result::Invalid;
    if (shots::get<uint32_t>(in) != revision)
        return Result::Stale;
    DoseValues values{};
    for (auto &value : values)
        value = shots::get<uint32_t>(in);
    return Result(dose.setTargets(dose.settings().mode, values, machine.busy));
}

Result setScale(const Machine &machine, const uint8_t *data, size_t size)
{
    auto &scale = machine.settings.scale;
    constexpr auto extended = identitySize + 1;
    auto secondary = scale.secondaryIdentity();
    if (size == extended && data[identitySize] == 0)
        secondary.reset();
    else if (size == extended + identitySize && data[identitySize] == 1)
        secondary = getIdentity(data + extended);
    else if (size != identitySize)
        return Result::Invalid;
    return Result(scale.setScaleAssignments(getIdentity(data), secondary, machine.busy, machine.store));
}

Result setSecondaryScale(const Machine &machine, const uint8_t *data, size_t size)
{
    if constexpr (groupCount == 1)
        return Result::Invalid;
    else
    {
        auto &scale = machine.settings.scale;
        const auto &primary = scale.scaleIdentity();
        if (!primary)
            return Result::Invalid;
        std::optional<scale::Identity> secondary;
        if (size == identitySize + 1 && data[0] == 1)
            secondary = getIdentity(data + 1);
        else if (size != 1 || data[0] != 0)
            return Result::Invalid;
        return Result(scale.setScaleAssignments(*primary, secondary, machine.busy, machine.store));
    }
}

Result setTea(const Machine &machine, const uint8_t *in, size_t size)
{
    if (size != 4)
        return Result::Invalid;
    const auto milliseconds = shots::get<uint32_t>(in);
    if (!milliseconds)
        return Result::Invalid;
    if (machine.busy)
        return Result::Busy;
    return machine.settings.writeTeaWaterSetting(milliseconds) ? Result::Ok : Result::Storage;
}

Result repairDoses(const Machine &machine, const uint8_t *in, size_t size, uint32_t revision)
{
    if (size < 26 || in[5] != 1)
        return Result::Invalid;
    const auto *end = in + size;
    if (shots::get<uint32_t>(in) != revision)
        return Result::Stale;
    DoseSettings next;
    next.mode = DoseMode(*in++);
    ++in;
    for (auto &value : next.targets)
        value = shots::get<uint32_t>(in);
    for (auto &name : next.names)
    {
        if (in == end)
            return Result::Invalid;
        const auto length = *in++;
        if (end - in < length)
            return Result::Invalid;
        const std::string_view text(reinterpret_cast<const char *>(in), length);
        if (text.size() > name.size() || text.find('\0') != std::string_view::npos)
            return Result::Invalid;
        std::copy(text.begin(), text.end(), name.begin());
        in += length;
    }
    return in == end ? Result(machine.settings.dose.repair(next, true, machine.busy)) : Result::Invalid;
}

Result write(const Machine &machine, Operation operation, const uint8_t *data, size_t size, uint32_t revision)
{
    auto &dose = machine.settings.dose;
    const auto *in = data;
    switch (operation)
    {
    case Operation::SetMode:
        if (size != 6 || data[5] != 1)
            return Result::Invalid;
        if (shots::get<uint32_t>(in) != revision)
            return Result::Stale;
        return Result(dose.setMode(DoseMode(data[4]), true, machine.busy));
    case Operation::SetTargets:
        return setTargets(machine, data, size, revision);
    case Operation::SetName:
    {
        if (!size)
            return Result::Invalid;
        const std::string_view name(reinterpret_cast<const char *>(data + 1), size - 1);
        return Result(dose.setName(Preset(data[0]), name, machine.busy));
    }
    case Operation::SetCleaning:
    case Operation::RepairCleaning:
    {
        const bool repair = operation == Operation::RepairCleaning;
        if (size != 17 || (repair && data[0] != 1))
            return Result::Invalid;
        ++in;
        const cleaning::Settings next{shots::get<uint32_t>(in), shots::get<uint32_t>(in),
                                      shots::get<uint32_t>(in), shots::get<uint32_t>(in)};
        return Result(repair ? machine.settings.repairCleaning(next, machine.busy) :
                               machine.settings.editCleaning(data[0], next, machine.busy));
    }
    case Operation::SetTea:
        return setTea(machine, data, size);
    case Operation::SetScale:
        return setScale(machine, data, size);
    case Operation::SetSecondaryScale:
        return setSecondaryScale(machine, data, size);
    case Operation::ResetCounters:
        if (size != 4 || data[3] != 1)
            return Result::Invalid;
        return machine.busy ? Result::Busy : reset(machine.state.usageCounters(), data[0], data[1], data[2]);
    case Operation::ClearDiagnostics:
        if (size != 1 || data[0] != 1)
            return Result::Invalid;
        if (machine.busy)
            return Result::Busy;
        diagnostics::journal.clear();
        return Result::Ok;
    case Operation::RepairDoses:
        return repairDoses(machine, data, size, revision);
    case Operation::Teach:
    {
        using scale::Program;
        if (size != 3 || data[0] > 3)
            return Result::Invalid;
        ++in;
        const auto weight = shots::get<uint16_t>(in);
        if (data[0] != 2 && weight)
            return Result::Invalid;
        if (data[0] == 3)
        {
            machine.settings.scale.disarmTeaching();
            return Result::Ok;
        }
        constexpr Program commands[]{Program::Idle, Program::Open, Program::Armed};
        return Result(machine.settings.teach(commands[data[0]], weight, machine.scaleStartBlocked));
    }
    case Operation::Calibrate:
    {
        if constexpr (!FLOWMETERS_ACTIVE)
            return Result::Invalid;
        if (size != 2 || data[0] > 2 || !installed(data[1]))
            return Result::Invalid;
        if (data[0] == 2)
        {
            machine.settings.scale.disarmCalibration(data[1]);
            return Result::Ok;
        }
        if (data[0] && machine.scaleStartBlocked)
            return Result::Busy;
        return Result(machine.settings.scale.calibrate(data[0], data[1]));
    }
    default:
        return Result::Invalid;
    }
}

Result searchScales(const Machine &machine, Writer out)
{
    static_assert(replyHeader + 1 + sizeof(scale::SearchResults::scales) + std::tuple_size_v<decltype(scale::SearchResults::scales)> <= replyLimit);
    if (const auto result = Result(machine.settings.scale.search(machine.busy)); result != Result::Ok)
        return result;
    const auto results = scale::searchResults();
    out.put(uint8_t(results.count));
    for (unsigned i = 0; i < results.count; ++i)
    {
        const auto &[identity, name] = results.scales[i];
        putIdentity(out, identity);
        out.text({name.data(), size_t(std::find(name.begin(), name.end(), '\0') - name.begin())});
    }
    return Result::Ok;
}

Result dispatch(const Machine &machine, const Request &request, uint32_t sessionToken, Writer out)
{
    const auto operation = Operation(request.bytes[1]);
    const auto *data = request.bytes.data() + headerSize;
    const auto size = request.size - headerSize;
    const auto revision = doseRevision(machine.settings.dose, sessionToken);
    switch (operation)
    {
    case Operation::Settings:
        if (size) return Result::Invalid;
        settings(machine.settings, sessionToken ? revision : 0, out);
        return Result::Ok;
    case Operation::Health:
        if (size) return Result::Invalid;
        health(out);
        return Result::Ok;
    case Operation::Counters:
        if (size) return Result::Invalid;
        counters(machine.state, out);
        return Result::Ok;
    case Operation::Diagnostics:
        return size == 2 ? diagnostic(data[0], data[1], out) : Result::Invalid;
    case Operation::History:
        return size == 1 ? history(machine.history, data[0], out) : Result::Invalid;
    case Operation::Live:
    {
        if (size != 17) return Result::Invalid;
        const auto *in = data + 1;
        const auto id = shots::get<shots::Id>(in);
        return live(machine, data[0], id, shots::get<uint64_t>(in), out);
    }
    case Operation::ScaleAssignments:
        if (size) return Result::Invalid;
        putIdentity(out, machine.settings.scale.scaleIdentity());
        putIdentity(out, machine.settings.scale.secondaryIdentity());
        return Result::Ok;
    case Operation::ScaleActivity:
        if (size) return Result::Invalid;
        for (const auto byte : telemetry::encodeActivity(machine.settings.activity(machine.state.snapshot().updatingFirmware)))
            out.put(byte);
        return Result::Ok;
    case Operation::SearchScales:
        // Starts the radio, so an observer without a session cannot use it.
        return size || !sessionToken ? Result::Invalid : searchScales(machine, out);
    default:
        return sessionToken ? write(machine, operation, data, size, revision) : Result::Invalid;
    }
}

Reply executeRequest(const Machine &machine, Session *session, const Request &request)
{
    const auto id = word(request, 6);
    if (request.size < headerSize || request.size > request.bytes.size() || request.bytes[0] != version || !id)
        return replyTo(request, Result::Invalid);
    if (session)
    {
        if (!session->token || token(request) != session->token || id < session->last)
            return replyTo(request, Result::Stale);
        if (id == session->last)
            return replyTo(request, Result::Duplicate);
        session->last = id;
    }
    auto reply = replyTo(request, Result::Ok);
    reply.bytes[headerSize] = uint8_t(dispatch(machine, request, session ? session->token : 0, Writer{reply}));
    return reply;
}
} // namespace

Reply execute(const Machine &machine, Session &session, const Request &request)
{
    return executeRequest(machine, &session, request);
}

Reply observe(const Machine &machine, const Request &request)
{
    return executeRequest(machine, nullptr, request);
}
} // namespace protocol
