#pragma once

#include <array>
#include <cstdint>
#include <ctime>

class PreferenceHelper;

namespace diagnostics
{
// Stable identifiers within the on-flash format. Keep additions before Count.
enum class Code : uint8_t
{
    SettingsUnreadable, SettingsWrite, HistoryUnreadable, HistoryWrite,
    JournalUnreadable, JournalWrite, AbnormalReset, WatchdogUnavailable, FlowSetup,
    ProbeRead, BoilerFill, NoFlow, ScaleUnavailable, ScaleAborted, ScaleSessionFailed,
    Count
};
enum class Source : uint8_t { Storage, Boot, Boiler, Flow, Scale };
enum class Severity : uint8_t { Warning, Error };
enum class Setting : uint8_t { Doses, Scale, Tea, Backflush, CalibrationOne, CalibrationTwo, Network, ShotBoot };

time_t synchronizedTime();
void watchClock();

struct Stamp
{
    uint32_t boot, uptimeSeconds, unixSeconds; // Zero means unknown boot or unsynchronized clock.
};

struct Event
{
    Stamp at;
    int32_t measurement;
    char firmware[40];
    Code code;
    uint8_t context;
    Source source;
    Severity severity;
};

struct Aggregate
{
    uint32_t count;
    Stamp first, last;
};

struct Log
{
    uint32_t format, size, boot;
    char firmware[40]; // Build that last wrote this record, for reset attribution on the next boot.
    std::array<Event, 20> events; // Oldest first; the window and totals are committed together.
    std::array<Aggregate, unsigned(Code::Count)> totals;
};
static_assert(sizeof(Event) <= 64);
static_assert(sizeof(Log::totals) <= 512);
static_assert(sizeof(Log) <= 20 * 64 + 512);

class Journal
{
    Log log{};
    std::array<uint32_t, unsigned(Code::Count)> active{};
    int64_t nextWriteAt = 0;
    bool dirty = false;
    bool writeBlocked = false;

public:
    // Machine task only. Context is a group number, Setting, or zero for a global condition.
    void begin(PreferenceHelper &store, int resetReason, const char *firmware);
    void record(Code code, uint8_t context = 0, int32_t measurement = 0, time_t now = synchronizedTime());
    void condition(Code code, uint8_t context, bool present, int32_t measurement = 0);
    void clear();
    void persist(PreferenceHelper &store, bool idle);
    const Log &entries() const;
    uint32_t activeContexts(Code code) const;
};

extern Journal journal;
} // namespace diagnostics
