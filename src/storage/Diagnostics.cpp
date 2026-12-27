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
constexpr int64_t writeIntervalUs = 60'000'000;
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
    {Source::Boot, Severity::Warning},    // FirmwareInstall
};
static_assert(std::size(kinds) == unsigned(Code::Count));
}

bool Log::valid() const { return format == currentFormat && size <= events.size(); }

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
    log.format = Log::currentFormat;
    // Record the reset once. Loading the baseline supplies the observing boot and the previous image.
    if (resetReason == ESP_RST_PANIC || resetReason == ESP_RST_INT_WDT || resetReason == ESP_RST_TASK_WDT ||
        resetReason == ESP_RST_WDT || resetReason == ESP_RST_BROWNOUT || resetReason == ESP_RST_PWR_GLITCH ||
        resetReason == ESP_RST_CPU_LOCKUP)
        record(Code::AbnormalReset, 0, resetReason);
    std::snprintf(log.firmware, sizeof(log.firmware), "%s", firmware);
    if (PreferenceHelper::storageErased)
        record(Code::SettingsUnreadable, uint8_t(Setting::All), dropped);
    load(store);
    dirty = true;
}

void Journal::load(PreferenceHelper &store)
{
    using Read = PreferenceHelper::Read;
    Log stored{};
    auto status = store.readDiagnostics(stored);
    if (status == Read::Unreadable)
    {
        status = store.dropDiagnostics();
        if (status == Read::Missing)
            record(Code::JournalUnreadable, 0, dropped);
    }
    if (status == Read::Unavailable)
    {
        loadState = LoadState::Retry;
        condition(Code::JournalUnreadable, 0, true);
        delayRetry();
        return;
    }

    loadState = LoadState::Ready;
    retryDelayUs = 0;
    condition(Code::JournalUnreadable, 0, false);
    log.boot = std::max(log.boot, stored.boot + 1);

    // Rebase this boot's stamps before prepending the tail of the older window.
    for (size_t i = 0; i < log.size; ++i)
    {
        auto &event = log.events[i];
        event.at.boot = log.boot;
        if (event.code == Code::AbnormalReset)
        {
            std::memcpy(event.firmware, stored.firmware, sizeof(event.firmware));
            event.firmware[sizeof(event.firmware) - 1] = '\0';
        }
    }
    const auto older = std::min<size_t>(stored.size, log.events.size() - log.size);
    if (older)
    {
        std::move_backward(log.events.begin(), log.events.begin() + log.size, log.events.begin() + log.size + older);
        std::copy_n(stored.events.begin() + stored.size - older, older, log.events.begin());
        log.size += older;
    }

    // Merge the complete totals, including occurrences already evicted from either window.
    for (size_t i = 0; i < log.totals.size(); ++i)
    {
        auto &total = log.totals[i];
        const auto &previous = stored.totals[i];
        if (!total.count)
            total = previous;
        else
        {
            total.first.boot = total.last.boot = log.boot;
            if (previous.count)
                total.first = previous.first;
            total.count += previous.count;
        }
    }
}

void Journal::delayRetry()
{
    retryDelayUs = retryDelayUs ? std::min(retryDelayUs * 2, maxRetryUs) : RetryDelay::interval;
    nextWrite.start(retryDelayUs);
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
    dirty = true;
    if (unsigned(code) >= log.totals.size())
        return;
    auto &total = log.totals[unsigned(code)];
    if (!total.count)
        total.first = stamp;
    total.last = stamp;
    ++total.count;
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

void Journal::lastingCondition(Code code, uint8_t context, bool present, int32_t measurement)
{
    const auto end = log.events.begin() + log.size;
    const bool known = present && std::any_of(log.events.begin(), end, [&](const Event &event) {
        return event.code == code && event.context == context && event.measurement == measurement &&
               event.at.boot < log.boot;
    });
    if (known)
        active[unsigned(code)] |= uint32_t{1} << context;
    else
        condition(code, context, present, measurement);
}

bool Journal::awaitingBaseline() const { return loadState == LoadState::Retry; }

void Journal::setBoot(uint32_t boot)
{
    if (boot == log.boot)
        return;
    const auto renumber = [this, boot](Stamp &stamp) {
        if (stamp.boot == log.boot)
            stamp.boot = boot;
    };
    for (size_t i = 0; i < log.size; ++i)
        renumber(log.events[i].at);
    for (auto &total : log.totals)
        if (total.count)
        {
            renumber(total.first);
            renumber(total.last);
        }
    log.boot = boot;
    dirty = true;
}

void Journal::clear()
{
    log.size = 0;
    log.events = {};
    log.totals = {};
    // Explicit clear bypasses normal batching. A failed save still backs off.
    // Allow replacement of an unavailable journal, without clearing live condition latches.
    nextWrite.clear();
    retryDelayUs = 0;
    loadState = LoadState::Ready;
    dirty = true;
}

void Journal::writeSoon() { nextWrite.clear(); }

void Journal::persist(PreferenceHelper &store, bool idle)
{
    if (!idle || !dirty || (nextWrite.pending() && !nextWrite.due()))
        return;
    if (loadState == LoadState::Retry)
    {
        load(store);
        if (loadState != LoadState::Ready)
            return;
    }
    const bool saved = store.writeDiagnostics(log);
    condition(Code::JournalWrite, 0, !saved);
    if (saved)
    {
        condition(Code::JournalUnreadable, 0, false);
        retryDelayUs = 0;
        nextWrite.start(writeIntervalUs);
    }
    else
        delayRetry();
    dirty = !saved;
}

const Log &Journal::entries() const { return log; }
uint32_t Journal::activeContexts(Code code) const { return active[unsigned(code)]; }
} // namespace diagnostics
