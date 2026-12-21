#include "protocol/Machine.h"

#include "Health.h"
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

bool validName(std::string_view name)
{
    if (name.size() > DoseSettings{}.names.front().size())
        return false;
    for (size_t i = 0; i < name.size();)
    {
        const auto lead = uint8_t(name[i++]);
        if (lead < 0x20 || lead == 0x7f)
            return false;
        if (lead < 0x80)
            continue;
        if (lead < 0xc2 || lead > 0xf4)
            return false;
        const size_t extra = lead < 0xe0 ? 1 : lead < 0xf0 ? 2 : 3;
        if (i + extra > name.size())
            return false;
        const auto first = uint8_t(name[i]);
        if ((lead == 0xe0 && first < 0xa0) || (lead == 0xed && first >= 0xa0) ||
            (lead == 0xf0 && first < 0x90) || (lead == 0xf4 && first >= 0x90))
            return false;
        for (size_t end = i + extra; i < end; ++i)
            if ((uint8_t(name[i]) & 0xc0) != 0x80)
                return false;
    }
    return true;
}

uint32_t doseRevision(const VolumetricsHelper &settings)
{
    return settings.scale.doseIntent() + (settings.pulseDoseRevision() << 13);
}

void settings(Machine machine, Writer out)
{
    static_assert(replyHeader + 6 + sizeof(DoseValues) + sizeof(DoseSettings::names) + 4 + 5 * 4 + 9 <= replyLimit);
    const auto &control = machine.settings.scale;
    const auto &doses = control.doseSettings();
    out.put(doseRevision(machine.settings));
    out.put(uint8_t(doses.mode));
    out.put(uint8_t(machine.settings.doseStorageFault()));
    for (const auto value : doses.targets)
        out.put(value);
    for (const auto &name : doses.names)
        out.text({name.data(), size_t(std::find(name.begin(), name.end(), '\0') - name.begin())});
    const auto &cleaning = machine.settings.cleaning();
    for (const auto value : {cleaning.pumpMs, cleaning.pauseMs, cleaning.cycles, cleaning.reminderEvery,
                             machine.settings.getTeaWaterSetting()})
        out.put(value);
    const auto &scale = control.scaleIdentity();
    out.put(uint8_t(scale.has_value()));
    if (scale)
    {
        for (const auto byte : scale->address)
            out.put(byte);
        out.put(scale->addressType);
        out.put(uint8_t(scale->driver));
    }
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
    out.put(uint8_t(cleaning.reminder[0] | (cleaning.reminder[1] << 1) | (cleaning.concurrentBrewing << 2)));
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
    constexpr unsigned perPage = 6;
    static_assert(replyHeader + 2 + perPage * sizeof(shots::StoredBytes) <= replyLimit);
    if (slot >= shots::capacity)
        return Result::Invalid;
    const auto end = std::min(slot + perPage, shots::capacity);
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

Result live(const StateHandler &state, unsigned group, shots::Id expected, uint64_t next, Writer out)
{
    constexpr unsigned perPage = 14;
    static_assert(replyHeader + 25 + perPage * (8 + 4 + 2) <= replyLimit);
    if (!installed(group))
        return Result::Invalid;
    const auto &shot = state.liveShot(group);
    if (expected && expected != shot.id())
        return Result::Stale;
    const auto end = shot.id() ? shot.nextIndex() : 0;
    const auto first = shot.id() ? shot.firstIndex() : 0;
    if (next > end)
        return Result::Invalid;
    const auto from = std::max(next, first);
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

Result write(Machine machine, Operation operation, const uint8_t *data, size_t size)
{
    auto &scale = machine.settings.scale;
    const auto *in = data;
    switch (operation)
    {
    case Operation::SetMode:
        if (size != 6 || data[5] != 1)
            return Result::Invalid;
        if (shots::get<uint32_t>(in) != doseRevision(machine.settings))
            return Result::Stale;
        return Result(scale.setMode(scale::Mode(data[4]), true, machine.busy, machine.store));
    case Operation::SetTargets:
    {
        if (size != 20)
            return Result::Invalid;
        if (shots::get<uint32_t>(in) != doseRevision(machine.settings))
            return Result::Stale;
        DoseValues values{};
        for (auto &value : values)
            value = shots::get<uint32_t>(in);
        return Result(machine.settings.setActiveTargets(values, machine.busy));
    }
    case Operation::SetName:
    {
        if (!size)
            return Result::Invalid;
        const std::string_view name(reinterpret_cast<const char *>(data + 1), size - 1);
        if (!validName(name))
            return Result::Invalid;
        return Result(scale.setDoseName(data[0], name, machine.busy, machine.store));
    }
    case Operation::SetCleaning:
    {
        if (size != 16)
            return Result::Invalid;
        const cleaning::Settings next{shots::get<uint32_t>(in), shots::get<uint32_t>(in),
                                      shots::get<uint32_t>(in), shots::get<uint32_t>(in)};
        return Result(machine.settings.saveCleaningSettings(next, machine.busy));
    }
    case Operation::SetTea:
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
    case Operation::SetScale:
    {
        if (size != 8)
            return Result::Invalid;
        scale::Identity identity{};
        std::copy_n(data, identity.address.size(), identity.address.begin());
        identity.addressType = data[6];
        identity.driver = scale::Driver(data[7]);
        return Result(scale.setScaleIdentity(identity, machine.busy, machine.store));
    }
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
    {
        if (size < 26 || data[5] != 1)
            return Result::Invalid;
        if (shots::get<uint32_t>(in) != doseRevision(machine.settings))
            return Result::Stale;
        DoseSettings next;
        next.mode = scale::Mode(*in++);
        ++in;
        for (auto &value : next.targets)
            value = shots::get<uint32_t>(in);
        const auto *end = data + size;
        for (auto &name : next.names)
        {
            if (in == end)
                return Result::Invalid;
            const auto length = *in++;
            if (end - in < length)
                return Result::Invalid;
            const std::string_view text(reinterpret_cast<const char *>(in), length);
            if (!validName(text))
                return Result::Invalid;
            std::copy(text.begin(), text.end(), name.begin());
            in += length;
        }
        return in == end ? Result(scale.repairSettings(next, true, machine.busy, machine.store)) : Result::Invalid;
    }
    default:
        return Result::Invalid;
    }
}

Result dispatch(Machine machine, const Request &request, Writer out)
{
    const auto operation = Operation(request.bytes[1]);
    const auto *data = request.bytes.data() + headerSize;
    const auto size = request.size - headerSize;
    switch (operation)
    {
    case Operation::Settings:
        if (size) return Result::Invalid;
        settings(machine, out);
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
        return live(machine.state, data[0], id, shots::get<uint64_t>(in), out);
    }
    default:
        return write(machine, operation, data, size);
    }
}
} // namespace

Reply execute(Machine machine, Session &session, const Request &request)
{
    const auto id = word(request, 6);
    if (request.size < headerSize || request.size > request.bytes.size() || request.bytes[0] != version || !id)
        return replyTo(request, Result::Invalid);
    if (!session.token || token(request) != session.token || id < session.last)
        return replyTo(request, Result::Stale);
    if (id == session.last)
        return replyTo(request, Result::Duplicate);
    session.last = id;
    auto reply = replyTo(request, Result::Ok);
    reply.bytes[headerSize] = uint8_t(dispatch(machine, request, Writer{reply}));
    return reply;
}
} // namespace protocol
