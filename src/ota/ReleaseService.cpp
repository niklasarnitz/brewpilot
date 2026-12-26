#include "ota/ReleaseService.h"
#include "config/BuildIdentity.h"
#include "ota/FirmwareUpdate.h"
#include "ota/HttpsGet.h"
#include "ota/UpdateController.h"
#include "utils/Hex.h"

#include <Arduino.h>
#include <algorithm>
#include <atomic>
#include <Preferences.h>
#include <esp_bt.h>
#include <esp_heap_caps.h>
#include <esp_random.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <mutex>
#include <utility>

namespace releaseService
{
namespace
{
enum class CheckResult : uint8_t { Complete, Transport, Format };
constexpr uint32_t busy = 1, sampling = 2, epochStep = 4;
std::atomic<uint32_t> readiness{busy}; // Epoch plus low state bits; only the machine loop writes it.
std::atomic<bool> confirmedBoot{false};
std::atomic<bool> directRestartBlocked{false};
std::atomic<int> installFailure{-1}; // An ota::Result for the machine loop to log.
std::atomic<uint32_t> brokerEpoch{0};
std::atomic<uint32_t> wifiEpoch{0};
// Bluetooth and a TLS connection don't fit in memory together. It waits for one check after each start,
// unless Wi-Fi and the clock take longer than this.
constexpr uint64_t checkStartSeconds = 15;
constexpr uint32_t checkLimitMs = 15000;
constexpr uint64_t installStartSeconds = 180; // Boiler, broker and boot confirmation included.
constexpr uint64_t restartDelaySeconds = 2;   // Home Assistant sees the accepted request first.
constexpr int workerStackBytes = 8192; // TLS and the shared verifier run on this task. A check uses 4.8 KB.
constexpr auto attemptKey = "OTA_ATTEMPT";

enum class BootOutcome : uint8_t { None, Prepared, Selected, Failed, Confirmed, Unconfirmed, Requested };

struct Attempt
{
    BootOutcome outcome = BootOutcome::None;
    // A stable tag without fw-: v plus three uint32_t components and two dots.
    std::array<char, 34> version{};

    static Attempt load()
    {
        Preferences store;
        Attempt value;
        if (!store.begin("brewpilot", true) || store.getBytes(attemptKey, &value, sizeof(value)) != sizeof(value))
            return {};
        if (value.outcome < BootOutcome::Prepared || value.outcome > BootOutcome::Requested ||
            value.version.back() != '\0' || value.version.front() != 'v' ||
            std::string_view(value.version.data() + 1).find_first_not_of("0123456789.") != std::string_view::npos)
            return {};
        return value;
    }

    bool save() const
    {
        Preferences store;
        return store.begin("brewpilot", false) && store.putBytes(attemptKey, this, sizeof(*this)) == sizeof(*this);
    }

    void reconcile()
    {
        if (outcome != BootOutcome::Prepared && outcome != BootOutcome::Selected)
            return;
        if (std::string_view(version.data()) != build::version)
        {
            outcome = BootOutcome::Failed;
            installFailure = int(ota::Result::None); // Interrupted, or the new image rolled back.
        }
        else
            outcome = outcome == BootOutcome::Selected ? BootOutcome::Confirmed : BootOutcome::Unconfirmed;
        save();
    }
};

bool releaseHeapAvailable(bool forInstall)
{
    // Measured on an S27: a check takes up to 73 KB, 4 KB of it a larger worker stack than now. A download
    // with MQTT connected used up 81 KB and crashed. The biggest single block is the 16.7 KB receive buffer.
    return heap_caps_get_free_size(MALLOC_CAP_8BIT) >= (forInstall ? 96 : 74) * 1024 &&
           heap_caps_get_largest_free_block(MALLOC_CAP_8BIT) >= 20 * 1024;
}

bool settledForReleaseWork()
{
    return !(readiness.load() & (busy | sampling));
}

struct Admission
{
    uint32_t machine;
    uint32_t wifi;

    ota::Result refusal() const
    {
        if (wifiEpoch != wifi)
            return ota::Result::Disconnected;
        // Every change of busy also changes the epoch. A machine that was busy at admission never matches.
        if ((readiness.load() & ~sampling) != (machine & ~(sampling | busy)))
            return ota::Result::Busy;
        return ota::Result::None;
    }
};

struct Work
{
    std::optional<ota::Release> install; // Empty while checking for a release.
    Admission admission{};
    ota::AttachTrust trust = nullptr;
    std::optional<ota::Release> newer;
    CheckResult checkResult = CheckResult::Transport;
    ota::Result outcome = ota::Result::None;
    Attempt attempt;
    ota::Result writeResult = ota::Result::None;
    std::atomic<bool> writePending{false};
    std::atomic<bool> downloading{false};
    std::atomic<bool> done{false};

    ota::Result saveAttempt()
    {
        writePending = true;
        while (writePending)
            vTaskDelay(1);
        return writeResult;
    }
};

ota::Result install(Work &work)
{
    if (const auto refusal = work.admission.refusal(); refusal != ota::Result::None)
        return refusal;
    // Write before the OTA session can change flash. A reset before recording selection
    // must never be advertised as a confirmed install, even if the target boots.
    work.attempt = {BootOutcome::Prepared};
    std::copy(work.install->tag.begin() + 3, work.install->tag.end(), work.attempt.version.begin());
    if (const auto failure = work.saveAttempt(); failure != ota::Result::None)
    {
        work.attempt = {};
        return failure;
    }
    auto result = work.admission.refusal();
    if (result == ota::Result::None)
    {
        directRestartBlocked = true;
        work.downloading = true;
        result = firmwareUpdate::download(work.install->imageUrl.c_str(), work.install->imageSize, work.install->signature, work.trust);
        work.downloading = false;
    }
    work.attempt.outcome = result == ota::Result::Installed ? BootOutcome::Selected : BootOutcome::Failed;
    // If writing selection fails, the durable Prepared record cannot confirm this boot.
    work.saveAttempt();
    directRestartBlocked = false;
    return result;
}

CheckResult checkLatest(ota::AttachTrust trust, std::optional<ota::Release> &newer)
{
    ota::HttpsGet response(ota::manifestUrl, trust);
    // The workflow attaches the manifest after it publishes a release, so a missing file is worth a retry too.
    // One start time for the whole check, moved back so that the stall timeout ends it after checkLimitMs.
    const uint32_t start = millis() - (ota::stallTimeoutMs - checkLimitMs);
    if (response.open(start) != ota::Result::None)
        return CheckResult::Transport;
    std::string manifest;
    char chunk[512];
    int bytes;
    while ((bytes = response.read(chunk, sizeof(chunk), start)) > 0)
    {
        if (manifest.size() + size_t(bytes) > ota::maxManifestBytes)
            return CheckResult::Format;
        manifest.append(chunk, size_t(bytes));
    }
    if (bytes < 0 || !response.complete())
        return CheckResult::Transport;
    const ota::RunningImage running{build::version, build::machine, BREWPILOT_PCB_REV, firmwareUpdate::slotCapacity()};
    return ota::parseManifest(manifest, running, newer) ? CheckResult::Complete : CheckResult::Format;
}

void run(void *argument)
{
    auto &work = *static_cast<Work *>(argument);
    if (work.install)
        work.outcome = install(work);
    else
        work.checkResult = checkLatest(work.trust, work.newer);
    work.done = true;
    vTaskDelete(nullptr);
}

void refreshTicket(std::string &ticket)
{
    std::array<uint8_t, ticketSize / 2> bytes{};
    esp_fill_random(bytes.data(), bytes.size());
    ticket.resize(ticketSize);
    hex::encode(bytes.data(), bytes.size(), ticket.data());
}

enum class StartCheck : uint8_t { Waiting, Running, Done };

struct Service
{
    std::mutex lock;
    ota::UpdateController controller{build::version};
    Work work;
    StartCheck startCheck = StartCheck::Waiting;
    bool working = false;
    bool wifi = false;
    std::optional<CheckResult> lastCheck;
    std::string_view commandStatus = "idle";
    Attempt recovered;
    Attempt lastAttempt;
    uint32_t issuedBrokerEpoch = 0;
    std::string mqttTicket;

    // Before the restart: the accepted request.
    Attempt request;
    uint64_t requestedAt = 0;
    bool restartDue = false;
    // After the restart: this boot installs the requested version.
    bool installing = false;
    bool bluetoothReleased = false; // Its memory went to the download. Only a restart brings it back.
    bool installed = false;
    bool failurePending = false; // Save it, or the next start reports the same failure again.

    void syncBroker()
    {
        const auto epoch = brokerEpoch.load();
        if (issuedBrokerEpoch != epoch)
        {
            issuedBrokerEpoch = epoch;
            mqttTicket.clear();
        }
    }

    bool claim()
    {
        mqttTicket.clear();
        const auto release = controller.requestInstall(!(readiness.load() & busy)); // persist() waits for the probe.
        if (!release)
            return false;
        request = {BootOutcome::Requested};
        std::copy(release->tag.begin() + 3, release->tag.end(), request.version.begin());
        requestedAt = 0;
        return true;
    }

    void launch()
    {
        work.done = false;
        working = true;
        work.admission = {readiness.load(), wifiEpoch.load()};
        if (xTaskCreatePinnedToCore(run, "release", workerStackBytes, &work, 1, nullptr, 0) != pdPASS)
        {
            work.outcome = ota::Result::Aborted;
            work.done = true;
        }
    }

    void failInstall(ota::Result result)
    {
        controller.finishInstall(result);
        installFailure = int(result);
        lastAttempt.outcome = BootOutcome::Failed;
        work.install.reset();
        installing = false;
        failurePending = true;
    }

    void collectCheck()
    {
        lastCheck = work.admission.wifi == wifiEpoch ? work.checkResult : CheckResult::Transport;
        controller.finishCheck(lastCheck == CheckResult::Complete, std::move(work.newer));
        startCheck = StartCheck::Done;
        if (!installing)
            return;
        // Install only the version that was approved before the restart.
        work.install = controller.requestInstall(true);
        if (!work.install)
            failInstall(ota::Result::Disconnected);
        else if (std::string_view(work.install->tag).substr(3) != lastAttempt.version.data())
            failInstall(ota::Result::BadRequest);
    }

    void collect()
    {
        if (work.done)
        {
            working = false;
            if (!work.install)
                return collectCheck();
            if (work.attempt.outcome != BootOutcome::None)
                lastAttempt = work.attempt;
            if (work.outcome != ota::Result::Installed)
                return failInstall(work.outcome);
            controller.finishInstall(work.outcome);
            work.install.reset();
            installed = true;
        }
        else if (work.downloading)
        {
            ota::Progress progress{};
            if (firmwareUpdate::tryProgress(progress) && progress.direct && progress.phase == ota::Phase::Receiving &&
                progress.size == work.install->imageSize)
                controller.received(progress.received);
        }
    }
};

Service &service()
{
    static Service updates;
    return updates;
}

} // namespace

void begin()
{
    auto &updates = service();
    updates.recovered = Attempt::load();
    if (updates.recovered.outcome != BootOutcome::Requested)
        return;
    // Use the request up before anything can go wrong, so a crash can't repeat it at every start.
    updates.recovered.outcome = BootOutcome::Prepared;
    if (!updates.recovered.save())
    {
        installFailure = int(ota::Result::FlashError);
        updates.recovered = {};
        return;
    }
    updates.lastAttempt = std::exchange(updates.recovered, {});
    updates.installing = true;
    // About 38 KB stay reserved for Bluetooth even while it is off.
    updates.bluetoothReleased = esp_bt_controller_mem_release(ESP_BT_MODE_BTDM) == ESP_OK;
}

bool mayStartBluetooth(uint64_t seconds)
{
    auto &updates = service();
    std::lock_guard lock(updates.lock);
    if (updates.installing)
    {
        if (updates.working || updates.installed || seconds < installStartSeconds)
            return false;
        updates.failInstall(ota::Result::Timeout);
        updates.startCheck = StartCheck::Done;
    }
    else if (updates.startCheck == StartCheck::Waiting && seconds >= checkStartSeconds)
        updates.startCheck = StartCheck::Done;
    return updates.startCheck == StartCheck::Done && !updates.bluetoothReleased; // poll() starts no check after this.
}

void skipCheck()
{
    auto &updates = service();
    std::lock_guard lock(updates.lock);
    if (updates.startCheck == StartCheck::Waiting && !updates.installing)
        updates.startCheck = StartCheck::Done;
}

bool checking()
{
    auto &updates = service();
    std::lock_guard lock(updates.lock);
    return updates.startCheck != StartCheck::Done;
}

bool installing()
{
    auto &updates = service();
    std::lock_guard lock(updates.lock);
    return updates.installing;
}

std::optional<int> takeInstallFailure()
{
    const int result = installFailure.exchange(-1);
    return result < 0 ? std::nullopt : std::optional(result);
}

void setMachineReady(bool safe, bool bootConfirmed, bool probeSettling)
{
    confirmedBoot = bootConfirmed;
    safe = safe && bootConfirmed;
    const auto previous = readiness.load();
    const bool changed = bool(previous & busy) == safe;
    readiness = (previous & ~(busy | sampling)) + (changed ? epochStep : 0) +
                (safe ? (probeSettling ? sampling : 0) : busy);
}

bool directRestartAllowed() { return !directRestartBlocked; }

void persist(bool idle, bool waterOff)
{
    auto &updates = service();
    std::unique_lock lock(updates.lock, std::try_to_lock);
    if (!lock)
        return;
    if (idle && confirmedBoot)
        updates.recovered.reconcile();
    // The caller logs the failure first.
    if (idle && waterOff && updates.failurePending && installFailure < 0)
    {
        updates.failurePending = false;
        updates.lastAttempt.save();
        if (updates.bluetoothReleased)
        {
            ESP.restart();
            return;
        }
    }
    if (updates.restartDue && !(readiness.load() & sampling))
    {
        updates.restartDue = false;
        const bool ready = idle && waterOff && settledForReleaseWork();
        if (ready && updates.request.save())
        {
            ESP.restart();
            return;
        }
        updates.controller.finishInstall(ready ? ota::Result::FlashError : ota::Result::Busy);
        installFailure = int(ready ? ota::Result::FlashError : ota::Result::Busy);
        updates.request = {};
    }
    auto &work = updates.work;
    if (!work.writePending)
        return;
    auto result = ota::Result::None;
    if (work.attempt.outcome == BootOutcome::Prepared)
    {
        result = work.admission.refusal();
        if (result == ota::Result::None && (!idle || (readiness.load() & sampling)))
            return;
    }
    else if (!(work.attempt.outcome == BootOutcome::Selected ? waterOff : idle))
        return;
    if (result == ota::Result::None && !work.attempt.save())
        result = ota::Result::FlashError;
    work.writeResult = result;
    work.writePending = false;
}

void resetMqtt() { ++brokerEpoch; }

void mqttInstall(std::string_view ticket)
{
    auto &updates = service();
    std::lock_guard lock(updates.lock);
    updates.syncBroker();
    if (updates.mqttTicket.empty() || ticket != updates.mqttTicket)
        updates.commandStatus = "stale";
    else
        updates.commandStatus = updates.claim() ? "accepted" : "busy";
}

void poll(bool wifi, bool clockSet, uint64_t seconds, ota::AttachTrust trust)
{
    auto &updates = service();
    std::lock_guard lock(updates.lock);
    updates.syncBroker();
    if (updates.wifi && !wifi)
        ++wifiEpoch;
    updates.wifi = wifi;
    if (updates.request.outcome == BootOutcome::Requested)
    {
        if (!updates.requestedAt)
            updates.requestedAt = seconds;
        else if (seconds >= updates.requestedAt + restartDelaySeconds)
            updates.restartDue = true;
    }
    if (updates.working)
        updates.collect();
    if (updates.working || !wifi || !releaseHeapAvailable(updates.work.install.has_value()))
        return;

    updates.work.trust = trust;
    if (updates.work.install)
    {
        if (settledForReleaseWork())
            updates.launch();
    }
    else if (updates.startCheck == StartCheck::Waiting && clockSet)
    {
        updates.controller.beginCheck(); // The only check of this start, so nothing else runs.
        updates.startCheck = StartCheck::Running;
        updates.work.checkResult = CheckResult::Transport; // Stands if the worker cannot start.
        updates.launch();
    }
}

Publication mqttStatus()
{
    auto &updates = service();
    std::lock_guard lock(updates.lock);
    updates.syncBroker();
    const bool settled = settledForReleaseWork();
    if (updates.controller.ready(true) && updates.mqttTicket.empty())
        refreshTicket(updates.mqttTicket);

    constexpr std::string_view checkStatus[] = {"complete", "transport", "format"};
    constexpr std::string_view outcomes[] = {"none", "pending", "pending", "failed", "confirmed", "unconfirmed", "pending"};
    const auto &attempt = updates.lastAttempt.outcome != BootOutcome::None ? updates.lastAttempt : updates.recovered;
    auto attributes = updates.controller.attributesJson(settled);
    attributes.pop_back();
    attributes.append(R"(,"check_status":")").append(updates.lastCheck ? checkStatus[unsigned(*updates.lastCheck)] : "idle");
    attributes.append(R"(","command_status":")").append(updates.commandStatus);
    attributes.append(R"(","boot_outcome":")").append(outcomes[unsigned(attempt.outcome)]);
    attributes.append(R"(","boot_target":)");
    if (attempt.outcome == BootOutcome::None)
        attributes.append("null}");
    else
        attributes.append("\"").append(attempt.version.data()).append("\"}");
    return {updates.controller.stateJson(), std::move(attributes), updates.mqttTicket};
}
} // namespace releaseService
