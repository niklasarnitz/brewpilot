#include "ota/ReleaseService.h"
#include "config/BuildIdentity.h"
#include "ota/FirmwareUpdate.h"
#include "ota/HttpsGet.h"
#include "ota/UpdateController.h"
#include "utils/Hex.h"

#include <algorithm>
#include <atomic>
#include <Preferences.h>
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
std::atomic<uint32_t> brokerEpoch{0};
std::atomic<uint32_t> wifiEpoch{0};
constexpr int64_t lanTicketLifetimeUs = 60000000;
constexpr unsigned checkCooldownSeconds = 90;
constexpr int workerStackBytes = 12288; // TLS and the shared verifier run on this task.
constexpr auto attemptKey = "OTA_ATTEMPT";

enum class BootOutcome : uint8_t { None, Prepared, Selected, Failed, Confirmed, Unconfirmed };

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
        if (value.outcome < BootOutcome::Prepared || value.outcome > BootOutcome::Unconfirmed ||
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
            outcome = BootOutcome::Failed;
        else
            outcome = outcome == BootOutcome::Selected ? BootOutcome::Confirmed : BootOutcome::Unconfirmed;
        save();
    }
};

bool releaseHeapAvailable()
{
    // Reserve space for TLS and JSON alongside the network services.
    return heap_caps_get_free_size(MALLOC_CAP_8BIT) >= 72 * 1024 &&
           heap_caps_get_largest_free_block(MALLOC_CAP_8BIT) >= 36 * 1024;
}

bool settledForReleaseWork()
{
    return !(readiness.load() & (busy | sampling)) && releaseHeapAvailable();
}

struct Admission
{
    uint32_t machine;
    uint32_t wifi;
    std::optional<uint32_t> broker;

    ota::Result refusal() const
    {
        if (wifiEpoch != wifi || (broker && brokerEpoch != *broker))
            return ota::Result::Disconnected;
        if ((machine & busy) || (readiness.load() & ~sampling) != (machine & ~sampling) || !releaseHeapAvailable())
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
    if (response.open() != ota::Result::None)
        return CheckResult::Transport;
    std::string manifest;
    char chunk[512];
    int bytes;
    while ((bytes = response.read(chunk, sizeof(chunk))) > 0)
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

std::string freshTicket()
{
    std::array<uint8_t, ticketSize / 2> bytes{};
    esp_fill_random(bytes.data(), bytes.size());
    std::string ticket(ticketSize, '0');
    hex::encode(bytes.data(), bytes.size(), ticket.data());
    return ticket;
}

struct Service
{
    std::mutex lock;
    ota::UpdateController controller{build::version};
    Work work;
    bool working = false;
    bool wifi = false;
    bool internet = false;
    bool mqttCheckPending = false;
    bool lanCheckPending = false;
    uint64_t operatingSeconds = 0;
    uint64_t checkAfter = 0;
    unsigned failedChecks = 0;
    std::optional<CheckResult> lastCheck;
    std::string_view commandStatus = "idle";
    std::optional<Attempt> recovered;
    Attempt lastAttempt;
    uint32_t issuedBrokerEpoch = 0;
    std::string mqttTicket;
    std::string lanTicket;
    int64_t lanExpiresAt = 0;
    std::string requestId;

    void clearTickets()
    {
        mqttTicket.clear();
        lanTicket.clear();
    }

    void syncBroker()
    {
        const auto epoch = brokerEpoch.load();
        if (issuedBrokerEpoch != epoch)
        {
            issuedBrokerEpoch = epoch;
            mqttTicket.clear();
            mqttCheckPending = false;
        }
    }

    bool claim(std::string_view supplied, bool mqtt)
    {
        if (!mqtt)
            expireLanTicket();
        auto &expected = mqtt ? mqttTicket : lanTicket;
        if (expected.empty() || supplied != expected)
            return false;
        const auto ticket = std::exchange(expected, {});
        const Admission admission{readiness.load(), wifiEpoch.load(), mqtt ? std::optional{issuedBrokerEpoch} : std::nullopt};
        auto install = controller.requestInstall(internet, !(admission.machine & sampling) && admission.refusal() == ota::Result::None);
        if (!install)
            return false;
        requestId = mqtt ? std::string{} : ticket;
        work.install = std::move(install);
        work.admission = admission;
        work.attempt = {};
        mqttCheckPending = false;
        lanCheckPending = false;
        clearTickets();
        return true;
    }

    bool canCheck() const
    {
        return wifi && !working && !work.install && settledForReleaseWork();
    }

    std::string_view requestCheck(bool &pending) const
    {
        if (!canCheck())
            return "busy";
        if (operatingSeconds < checkAfter)
            return "rate_limited";
        pending = true; // Handoff to the next network poll only.
        return {};
    }

    void expireLanTicket()
    {
        if (esp_timer_get_time() >= lanExpiresAt)
            lanTicket.clear();
    }

    void launch()
    {
        work.done = false;
        working = true;
        if (xTaskCreatePinnedToCore(run, "release", workerStackBytes, &work, 1, nullptr, 0) != pdPASS)
        {
            work.outcome = ota::Result::Aborted;
            work.done = true;
        }
    }

    void collectCheck(uint64_t now)
    {
        lastCheck = work.admission.wifi == wifiEpoch ? work.checkResult : CheckResult::Transport;
        internet = lastCheck == CheckResult::Complete;
        controller.finishCheck(internet, std::move(work.newer));
        if (internet)
        {
            failedChecks = 0;
            checkAfter = now + checkCooldownSeconds;
            return;
        }
        clearTickets();
        const unsigned base = lastCheck == CheckResult::Transport ? 120 : 900;
        checkAfter = now + std::min(3600u, base << failedChecks);
        failedChecks = std::min(failedChecks + 1, 5u);
    }

    void collect(uint64_t now)
    {
        if (work.done)
        {
            if (work.install)
            {
                controller.finishInstall(work.outcome);
                if (work.attempt.outcome != BootOutcome::None)
                    lastAttempt = work.attempt;
                work.install.reset();
            }
            else
                collectCheck(now);
            working = false;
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

std::atomic<Service *> persistenceService{nullptr};

Service &service()
{
    static Service updates;
    return updates;
}

void appendTicket(std::string &json, std::string_view key, const std::string &ticket)
{
    json.append(",\"").append(key).append("\":");
    if (ticket.empty())
        json += "null";
    else
        json.append("\"").append(ticket).append("\"");
}
} // namespace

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
    // Don't construct network state or wait on its initialization in the machine loop.
    const auto updates = persistenceService.load();
    if (!updates)
        return;
    std::unique_lock lock(updates->lock, std::try_to_lock);
    if (!lock)
        return;
    if (idle && confirmedBoot)
        updates->recovered->reconcile();
    auto &work = updates->work;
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

void mqttCheck()
{
    auto &updates = service();
    std::lock_guard lock(updates.lock);
    updates.syncBroker();
    if (const auto refusal = updates.requestCheck(updates.mqttCheckPending); !refusal.empty())
        updates.commandStatus = refusal;
}

void mqttInstall(std::string_view ticket)
{
    auto &updates = service();
    std::lock_guard lock(updates.lock);
    updates.syncBroker();
    if (updates.mqttTicket.empty() || ticket != updates.mqttTicket)
        updates.commandStatus = "stale";
    else
        updates.commandStatus = updates.claim(ticket, true) ? "accepted" : "busy";
}

void lanCheck()
{
    auto &updates = service();
    std::lock_guard lock(updates.lock);
    updates.requestCheck(updates.lanCheckPending);
}

bool lanInstall(std::string_view ticket)
{
    auto &updates = service();
    std::lock_guard lock(updates.lock);
    return updates.claim(ticket, false);
}

std::string lanStatus()
{
    auto &updates = service();
    std::lock_guard lock(updates.lock);
    const bool settled = settledForReleaseWork();
    const bool ready = updates.controller.ready(updates.internet, settled);
    updates.expireLanTicket();
    if (ready && updates.lanTicket.empty())
    {
        updates.lanTicket = freshTicket();
        updates.lanExpiresAt = esp_timer_get_time() + lanTicketLifetimeUs;
    }
    auto json = updates.controller.stateJson();
    json.back() = ',';
    const auto attributes = updates.controller.attributesJson(updates.internet, settled);
    json.append(attributes, 1, attributes.size() - 2);
    static const auto bootId = [] {
        uint32_t id;
        esp_fill_random(&id, sizeof(id));
        return id;
    }();
    json.append(",\"boot_id\":").append(std::to_string(bootId));
    json.append(",\"boot_confirmed\":").append(confirmedBoot ? "true" : "false");
    appendTicket(json, "ticket", ready ? updates.lanTicket : std::string{});
    appendTicket(json, "request_id", updates.requestId);
    return json.append("}");
}

void poll(bool wifi, uint64_t seconds, ota::AttachTrust trust)
{
    auto &updates = service();
    std::lock_guard lock(updates.lock);
    updates.syncBroker();
    updates.operatingSeconds = seconds;
    if (!updates.recovered)
    {
        updates.recovered = Attempt::load();
        persistenceService = &updates;
    }
    const bool mqttCheck = std::exchange(updates.mqttCheckPending, false);
    const bool lanCheck = std::exchange(updates.lanCheckPending, false);
    if (mqttCheck)
        updates.commandStatus = "busy"; // A state change before this poll drops the press.
    if (updates.wifi && !wifi)
    {
        ++wifiEpoch;
        updates.internet = false;
        updates.clearTickets();
    }
    updates.wifi = wifi;
    if (!wifi)
        updates.controller.beginCheck(seconds, false);
    if (updates.working)
        updates.collect(seconds);
    if (updates.working)
        return;

    updates.work.trust = trust;
    if (updates.work.install)
    {
        const auto refusal = updates.work.admission.refusal();
        if (refusal == ota::Result::None)
            updates.launch();
        else
        {
            updates.controller.finishInstall(refusal);
            updates.work.install.reset();
        }
    }
    else if (seconds >= updates.checkAfter && updates.canCheck())
    {
        if (updates.controller.beginCheck(seconds, true, lanCheck || mqttCheck || updates.failedChecks))
        {
            updates.work.admission = {readiness.load(), wifiEpoch.load(), std::nullopt};
            updates.work.checkResult = CheckResult::Transport; // Stands if the worker cannot start.
            updates.clearTickets();
            if (mqttCheck)
                updates.commandStatus = "accepted";
            updates.launch();
        }
    }
}

Publication mqttStatus()
{
    auto &updates = service();
    std::lock_guard lock(updates.lock);
    updates.syncBroker();
    const bool settled = settledForReleaseWork();
    if (updates.controller.ready(updates.internet, true) && updates.mqttTicket.empty())
        updates.mqttTicket = freshTicket();

    constexpr std::string_view checkStatus[] = {"complete", "transport", "format"};
    constexpr std::string_view outcomes[] = {"none", "pending", "pending", "failed", "confirmed", "unconfirmed"};
    const auto &attempt = updates.lastAttempt.outcome != BootOutcome::None ? updates.lastAttempt : updates.recovered.value_or(Attempt{});
    auto attributes = updates.controller.attributesJson(updates.internet, settled, false);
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
