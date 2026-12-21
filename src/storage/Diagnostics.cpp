#include "storage/Diagnostics.h"

#include "storage/PreferenceHelper.h"
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <esp_sntp.h>
#include <esp_system.h>
#include <esp_timer.h>

namespace diagnostics
{
namespace
{
constexpr uint32_t format = 2;
constexpr size_t v1Size = 1672; // Same prefix, but only the first 15 aggregate slots.
constexpr int64_t writeIntervalUs = 60'000'000;
constexpr int64_t firstRetryUs = 5'000'000;
constexpr int64_t maxRetryUs = 300'000'000;
std::atomic clockSynchronized{false};
constexpr struct { Source source; Severity severity; } kinds[] = {
    {Source::Storage, Severity::Error},   // SettingsUnreadable
    {Source::Storage, Severity::Error},   // SettingsWrite
    {Source::Storage, Severity::Error},   // HistoryUnreadable
    {Source::Storage, Severity::Error},   // HistoryWrite
    {Source::Storage, Severity::Error},   // JournalUnreadable
    {Source::Storage, Severity::Error},   // JournalWrite
    {Source::Boot, Severity::Error},      // AbnormalReset
    {Source::Boot, Severity::Error},      // WatchdogUnavailable
    {Source::Flow, Severity::Error},      // FlowSetup
    {Source::Boiler, Severity::Error},    // ProbeRead
    {Source::Boiler, Severity::Warning},  // BoilerFill
    {Source::Flow, Severity::Warning},    // NoFlow
    {Source::Scale, Severity::Error},     // ScaleUnavailable
    {Source::Scale, Severity::Error},     // ScaleAborted
    {Source::Scale, Severity::Error},     // ScaleSessionFailed
    {Source::Scale, Severity::Error},     // ScaleHandoffTimeout
    {Source::Scale, Severity::Warning},   // ScaleReadingLost
    {Source::Scale, Severity::Warning},   // ScaleCupRemoved
};
static_assert(std::size(kinds) == unsigned(Code::Count));
}

Journal journal;

void watchClock()
{
    clockSynchronized = false;
    esp_sntp_set_time_sync_notification_cb([](timeval *) { clockSynchronized = true; });
}

time_t synchronizedTime() { return clockSynchronized ? time(nullptr) : 0; }

void Journal::begin(PreferenceHelper &store, int resetReason, const char *firmware)
{
    *this = {};
    size_t length = 0;
    const auto read = store.readDiagnostics(log, length);
    const bool legacy = length == v1Size && log.format == 1;
    const bool current = length == sizeof(log) && log.format == format;
    writeBlocked = read != PreferenceHelper::Read::Missing &&
                   ((!legacy && !current) || log.size > log.events.size());
    if (writeBlocked)
        log = {};
    else
    {
        ++log.boot;
        if (legacy)
            std::for_each_n(log.events.begin(), log.size, [](Event &event) {
                if (event.code == Code::ScaleAborted)
                    event.measurement = int32_t(ScaleAbort::Unknown);
            });
    }
    log.format = format;
    // A reset belongs to the image that was running, not necessarily this image after rollback.
    if (resetReason == ESP_RST_PANIC || resetReason == ESP_RST_INT_WDT || resetReason == ESP_RST_TASK_WDT ||
        resetReason == ESP_RST_WDT || resetReason == ESP_RST_BROWNOUT || resetReason == ESP_RST_PWR_GLITCH ||
        resetReason == ESP_RST_CPU_LOCKUP)
        record(Code::AbnormalReset, 0, resetReason);
    std::snprintf(log.firmware, sizeof(log.firmware), "%s", firmware);
    condition(Code::JournalUnreadable, 0, writeBlocked);
    dirty = true;
}

void Journal::record(Code code, uint8_t context, int32_t measurement, time_t now)
{
    if (log.size == log.events.size())
    {
        std::move(log.events.begin() + 1, log.events.end(), log.events.begin());
        --log.size;
    }
    const Stamp stamp{log.boot, uint32_t(esp_timer_get_time() / 1000000),
                      now > 1700000000 && uint64_t(now) <= UINT32_MAX ? uint32_t(now) : 0};
    auto &event = log.events[log.size++];
    const auto kind = kinds[unsigned(code)];
    event = {stamp, measurement, {}, code, context, kind.source, kind.severity};
    std::memcpy(event.firmware, log.firmware, sizeof(event.firmware));
    event.firmware[sizeof(event.firmware) - 1] = '\0';
    auto &total = log.totals[unsigned(code)];
    if (!total.count)
        total.first = stamp;
    total.last = stamp;
    ++total.count;
    dirty = true;
}

void Journal::condition(Code code, uint8_t context, bool present, int32_t measurement)
{
    auto &bits = active[unsigned(code)];
    const uint32_t bit = uint32_t{1} << context;
    if (!present)
        bits &= ~bit;
    else if (!(bits & bit))
    {
        bits |= bit;
        record(code, context, measurement);
    }
}

void Journal::clear()
{
    log.size = 0;
    log.events = {};
    log.totals = {};
    // An explicit reset may replace an unreadable journal. Do not clear the live condition latches.
    writeBlocked = false;
    dirty = true;
}

void Journal::persist(PreferenceHelper &store, bool idle)
{
    if (!idle || !dirty || writeBlocked)
        return;
    const auto now = esp_timer_get_time();
    if (now < nextWriteAt)
        return;
    const bool saved = store.writeDiagnostics(log);
    condition(Code::JournalWrite, 0, !saved);
    if (saved)
    {
        condition(Code::JournalUnreadable, 0, false);
        retryDelayUs = 0;
        nextWriteAt = now + writeIntervalUs;
    }
    else
    {
        retryDelayUs = retryDelayUs ? std::min(retryDelayUs * 2, maxRetryUs) : firstRetryUs;
        nextWriteAt = now + retryDelayUs;
    }
    dirty = !saved;
}

const Log &Journal::entries() const { return log; }
uint32_t Journal::activeContexts(Code code) const { return active[unsigned(code)]; }
} // namespace diagnostics
