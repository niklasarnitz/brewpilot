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
// Three counters catch what happened in between, even if it looks the same again now.
// Counter     | Goes up when                     | Changed by          | Blocks
// readiness   | the machine becomes busy or idle | machine loop        | an install if the machine was used since its admission
// wifiEpoch   | Wi-Fi is lost or paused          | network task        | an install or a check result from before that
// brokerEpoch | the broker connection changes    | MQTT, network, loop | an install request with an earlier ticket
std::atomic<uint32_t> readiness{busy}; // Epoch plus low state bits; only the machine loop writes it.
std::atomic<uint32_t> wifiEpoch{0};
std::atomic<uint32_t> brokerEpoch{0}; // Not under the service lock: the MQTT callbacks and machine loop must not wait.
std::atomic<bool> confirmedBoot{false};
std::atomic<bool> directRestartBlocked{false};
std::atomic<int> installFailure{-1}; // An ota::Result for the machine loop to log.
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

enum class Step : uint8_t
{
    Running,
    Saving, // Waits for the machine loop to write the attempt.
    Downloading,
    Done,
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
    std::atomic<Step> step{Step::Done};

    ota::Result saveAttempt()
    {
        step = Step::Saving;
        while (step == Step::Saving)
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
        work.step = Step::Downloading;
        result = firmwareUpdate::download(work.install->imageUrl.c_str(), work.install->imageSize, work.install->signature, work.trust);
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
    work.step = Step::Done;
    vTaskDelete(nullptr);
}

void refreshTicket(std::string &ticket)
{
    std::array<uint8_t, ticketSize / 2> bytes{};
    esp_fill_random(bytes.data(), bytes.size());
    ticket.resize(ticketSize);
    hex::encode(bytes.data(), bytes.size(), ticket.data());
}

// Everything that happens between two starts. The order matters for installing().
enum class Stage : uint8_t
{
    // A normal start.
    CheckDue, // Waits for Wi-Fi and the clock. Bluetooth waits, too.
    Checking,
    Idle,
    Requested,  // Home Assistant sees the accepted request first.
    RestartDue, // The machine loop saves the request and restarts, or drops it if the machine is in use.
    // The start after a request, with Bluetooth off.
    InstallCheckDue,
    InstallChecking,
    InstallDue, // Waits for the boiler, the boot confirmation and memory.
    Installing,
    Installed, // The restart follows.
    // The machine loop saves the failure, or the next start reports it again. Then Idle, or a restart
    // if Bluetooth's memory is gone.
    Failed,
};

struct Service
{
    std::mutex lock;
    ota::UpdateController controller{build::version};
    Work work;
    Stage stage = Stage::CheckDue;
    bool wifi = false; // At the last poll.
    std::optional<CheckResult> lastCheck;
    std::string_view commandStatus = "idle";
    Attempt recovered;
    Attempt lastAttempt;
    uint32_t issuedBrokerEpoch = 0;
    std::string mqttTicket;

    Attempt request;
    uint64_t requestedAt = 0;
    bool bluetoothReleased = false; // Its memory went to the download. Only a restart brings it back.

    bool checkPending() const
    {
        return stage == Stage::CheckDue || stage == Stage::Checking || stage == Stage::InstallCheckDue ||
               stage == Stage::InstallChecking;
    }
    bool installing() const { return stage >= Stage::InstallCheckDue && stage <= Stage::Installed; }
    bool working() const
    {
        return stage == Stage::Checking || stage == Stage::InstallChecking || stage == Stage::Installing;
    }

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
        // After a failure the restart would drop the request.
        if (stage == Stage::Failed)
            return false;
        const auto release = controller.requestInstall(!(readiness.load() & busy)); // persist() waits for the probe.
        if (!release)
            return false;
        request = {BootOutcome::Requested};
        std::copy(release->tag.begin() + 3, release->tag.end(), request.version.begin());
        requestedAt = 0;
        stage = Stage::Requested;
        return true;
    }

    void launch(Stage next)
    {
        stage = next;
        work.step = Step::Running;
        work.admission = {readiness.load(), wifiEpoch.load()};
        if (xTaskCreatePinnedToCore(run, "release", workerStackBytes, &work, 1, nullptr, 0) != pdPASS)
        {
            work.outcome = ota::Result::Aborted;
            work.step = Step::Done;
        }
    }

    void failInstall(ota::Result result)
    {
        controller.finishInstall(result);
        installFailure = int(result);
        lastAttempt.outcome = BootOutcome::Failed;
        work.install.reset();
        stage = Stage::Failed;
    }

    void collectCheck()
    {
        lastCheck = work.admission.wifi == wifiEpoch ? work.checkResult : CheckResult::Transport;
        controller.finishCheck(lastCheck == CheckResult::Complete, std::move(work.newer));
        if (stage == Stage::Checking)
        {
            stage = Stage::Idle;
            return;
        }
        // Install only the version that was approved before the restart.
        work.install = controller.requestInstall(true);
        if (!work.install)
            failInstall(ota::Result::Disconnected);
        else if (std::string_view(work.install->tag).substr(3) != lastAttempt.version.data())
            failInstall(ota::Result::BadRequest);
        else
            stage = Stage::InstallDue;
    }

    void collect()
    {
        const auto step = work.step.load();
        if (step == Step::Done)
        {
            if (stage != Stage::Installing)
                return collectCheck();
            if (work.attempt.outcome != BootOutcome::None)
                lastAttempt = work.attempt;
            if (work.outcome != ota::Result::Installed)
                return failInstall(work.outcome);
            controller.finishInstall(work.outcome);
            work.install.reset();
            stage = Stage::Installed;
        }
        else if (step == Step::Downloading)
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
    updates.stage = Stage::InstallCheckDue;
    // About 38 KB stay reserved for Bluetooth even while it is off.
    updates.bluetoothReleased = esp_bt_controller_mem_release(ESP_BT_MODE_BTDM) == ESP_OK;
}

bool mayStartBluetooth(uint64_t seconds)
{
    auto &updates = service();
    std::lock_guard lock(updates.lock);
    if (updates.installing())
    {
        if (updates.working() || updates.stage == Stage::Installed || seconds < installStartSeconds)
            return false;
        updates.failInstall(ota::Result::Timeout);
    }
    else if (updates.stage == Stage::CheckDue && seconds >= checkStartSeconds)
        updates.stage = Stage::Idle;
    return !updates.checkPending() && !updates.bluetoothReleased; // poll() starts no check after this.
}

void skipCheck()
{
    auto &updates = service();
    std::lock_guard lock(updates.lock);
    if (updates.stage == Stage::CheckDue)
        updates.stage = Stage::Idle;
}

bool checking()
{
    auto &updates = service();
    std::lock_guard lock(updates.lock);
    return updates.checkPending();
}

bool installing()
{
    auto &updates = service();
    std::lock_guard lock(updates.lock);
    return updates.installing();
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
    if (idle && waterOff && updates.stage == Stage::Failed && installFailure < 0)
    {
        updates.stage = Stage::Idle;
        updates.lastAttempt.save();
        if (updates.bluetoothReleased)
        {
            ESP.restart();
            return;
        }
    }
    if (updates.stage == Stage::RestartDue && !(readiness.load() & sampling))
    {
        const bool ready = idle && waterOff && settledForReleaseWork();
        if (ready && updates.request.save())
        {
            ESP.restart();
            return;
        }
        updates.controller.finishInstall(ready ? ota::Result::FlashError : ota::Result::Busy);
        installFailure = int(ready ? ota::Result::FlashError : ota::Result::Busy);
        updates.stage = Stage::Idle;
    }
    auto &work = updates.work;
    if (work.step != Step::Saving)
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
    work.step = Step::Running;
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
    if (updates.stage == Stage::Requested)
    {
        if (!updates.requestedAt)
            updates.requestedAt = seconds;
        else if (seconds >= updates.requestedAt + restartDelaySeconds)
            updates.stage = Stage::RestartDue;
    }
    if (updates.working())
        updates.collect();
    if (updates.working() || !wifi || !releaseHeapAvailable(updates.stage == Stage::InstallDue))
        return;

    updates.work.trust = trust;
    if (updates.stage == Stage::InstallDue)
    {
        if (settledForReleaseWork())
            updates.launch(Stage::Installing);
    }
    else if ((updates.stage == Stage::CheckDue || updates.stage == Stage::InstallCheckDue) && clockSet)
    {
        updates.controller.beginCheck(); // The only check of this start, so nothing else runs.
        updates.work.checkResult = CheckResult::Transport; // Stands if the worker cannot start.
        updates.launch(updates.stage == Stage::CheckDue ? Stage::Checking : Stage::InstallChecking);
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
