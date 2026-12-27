#pragma once

#include "storage/RetryDelay.h"
#include <array>
#include <cstddef>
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
    ProbeRead, BoilerFill, NoFlow, ScaleUnavailable, ScaleAborted, ScaleSessionFailed, ScaleHandoffTimeout,
    ScaleReadingLost, ScaleCupRemoved,
    FirmwareInstall, // Measurement: ota::Result. No total, the stored format has 18.
    Count
};
enum class Source : uint8_t { Storage, Boot, Boiler, Flow, Scale };
enum class Severity : uint8_t { Warning, Error };
enum class Setting : uint8_t
{
    // Older firmware recorded flow meter calibrations as 4 and 5.
    Doses, Scale, Tea, Backflush, Network = 6, ShotBoot, Usage, ShotIdentity, ShotNamespace,
    LanIdentity, // No longer recorded, but stored journals can still hold it.
    MachineName,
    All, // The whole settings partition.
};
// Measurement of an unreadable setting or journal that was deleted. A failed read has zero.
constexpr int32_t dropped = 1;
// Context of HistoryUnreadable for deleted shots. Measurement: their slots as a bit mask.
constexpr uint8_t droppedShots = 1;
// ScaleAborted uses measurement for the cause, not a potentially stale weight.
// WaterInterlock means the tared scale moved outside zero tolerance before opening.
enum class ScaleAbort : int32_t
{
    Unknown, LinkLost, CupRemoved, TareTimeout, TareChanged, PourTimeout, InsufficientPulses,
    InvalidSettlement, NoLearnableFlow, ImplausiblePeak, WaterInterlock, InvalidDuration
};

time_t synchronizedTime();
void watchClock();

struct Stamp
{
    // Zero means unknown boot or unsynchronized clock.
    uint32_t boot;
    uint32_t uptimeSeconds;
    uint32_t unixSeconds;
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
    Stamp first;
    Stamp last;
};

struct Log
{
    static constexpr uint32_t currentFormat = 2;
    uint32_t format;
    uint32_t size;
    uint32_t boot;
    char firmware[40]; // Build that last wrote this record, for reset attribution on the next boot.
    std::array<Event, 20> events; // Oldest first; the window and totals are committed together.
    std::array<Aggregate, 18> totals; // Fixed format capacity; appending a code does not change the blob.

    bool valid() const;
};
static_assert(unsigned(Code::FirmwareInstall) == std::tuple_size_v<decltype(Log::totals)>);
static_assert(sizeof(Stamp) == 12 && sizeof(Event) == 60 && sizeof(Aggregate) == 28);
static_assert(offsetof(Log, events) == 52 && offsetof(Log, totals) == 1252 && sizeof(Log) == 1756);
static_assert(sizeof(Log) <= 20 * 64 + 512);

class Journal
{
    enum class LoadState { Ready, Retry };
    Log log{};
    std::array<uint32_t, unsigned(Code::Count)> active{};
    RetryDelay nextWrite;
    int64_t retryDelayUs = 0;
    bool dirty = false;
    LoadState loadState = LoadState::Ready;

    void load(PreferenceHelper &store);
    void delayRetry();

public:
    // Machine task only. Context is a group, Setting, history slot, or zero for a global condition.
    void begin(PreferenceHelper &store, int resetReason, const char *firmware);
    void record(Code code, uint8_t context = 0, int32_t measurement = 0, time_t now = synchronizedTime());
    void condition(Code code, uint8_t context, bool present, int32_t measurement = 0);
    // For a fault that outlives a reboot: stays active, but isn't recorded again while the window still
    // holds the same fault from an earlier boot.
    void lastingCondition(Code code, uint8_t context, bool present, int32_t measurement);
    bool awaitingBaseline() const;
    // Replaces the provisional number of this boot once the shot history has reserved one.
    void setBoot(uint32_t boot);
    void clear();
    void persist(PreferenceHelper &store, bool idle);
    void writeSoon(); // Skips the batching once.
    const Log &entries() const;
    uint32_t activeContexts(Code code) const;
};

extern Journal journal;
} // namespace diagnostics
