#include "network/ReleaseService.h"
#include "network/HomeAssistantUpdate.h"
#include "ble/FirmwareUpdate.h"
#include "ble/Telemetry.h"

#include <algorithm>
#include <atomic>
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
using homeAssistant::firmware::Controller;
using homeAssistant::firmware::Command;
using firmware_releases::Selector;
using firmware_releases::Update;
std::atomic<uint32_t> readiness{1}; // Odd while busy. Only the machine loop writes it.
std::atomic<bool> confirmedBoot{false};
std::atomic<uint32_t> brokerEpoch{0};
std::atomic<uint32_t> wifiEpoch{0};
constexpr int64_t lanTicketLifetimeUs = 60000000;
constexpr unsigned secondsPerGitHubRequest = 90; // Sustained budget: 40 release-list requests per hour.
constexpr int workerStackBytes = 12288; // TLS and the shared verifier run on this task.

bool releaseHeapAvailable()
{
    // Reserve space for TLS and JSON alongside the network services. Check again before each page.
    return heap_caps_get_free_size(MALLOC_CAP_8BIT) >= 72 * 1024 &&
           heap_caps_get_largest_free_block(MALLOC_CAP_8BIT) >= 36 * 1024;
}

struct Admission
{
    uint32_t machine;
    uint32_t wifi;
    std::optional<uint32_t> broker;

    bool valid() const
    {
        return !(machine & 1) && readiness == machine && wifiEpoch == wifi && (!broker || brokerEpoch == *broker);
    }
};

struct Work
{
    std::optional<Update> install;
    Admission admission{};
    firmware_releases::AttachTrust trust = nullptr;
    std::optional<Selector> scan;
    unsigned requests = 0;
    ota::Result outcome = ota::Result::None;
    std::atomic<bool> downloading{false};
    std::atomic<bool> done{false};
};

void run(void *argument)
{
    auto &work = *static_cast<Work *>(argument);
    if (work.install)
    {
        work.outcome = ota::Result::Busy;
        if (work.admission.valid() && releaseHeapAvailable())
        {
            const auto download = firmware_releases::prepareGitHubDownload(*work.install, work.trust);
            if (!download)
                work.outcome = ota::Result::Disconnected;
            else if (work.admission.valid())
            {
                work.downloading = true;
                work.outcome = firmwareUpdate::download(download->url.c_str(), work.install->imageSize, download->signature);
                work.downloading = false;
            }
        }
    }
    else
    {
        work.scan.emplace(BREWPILOT_FIRMWARE_VERSION, telemetry::machine, BREWPILOT_PCB_REV, firmwareUpdate::slotCapacity());
        if (!firmware_releases::scanGitHub(*work.scan, work.trust, work.requests, [&work] {
                return work.admission.valid() && releaseHeapAvailable();
            }))
            work.scan.reset();
    }
    work.done = true;
    vTaskDelete(nullptr);
}

std::string freshTicket()
{
    std::array<uint8_t, ticketSize / 2> bytes{};
    esp_fill_random(bytes.data(), bytes.size());
    constexpr std::string_view hex = "0123456789abcdef";
    std::string ticket(ticketSize, '0');
    for (size_t i = 0; i < bytes.size(); ++i)
    {
        ticket[2 * i] = hex[bytes[i] >> 4];
        ticket[2 * i + 1] = hex[bytes[i] & 15];
    }
    return ticket;
}

struct Service
{
    std::mutex lock;
    Controller controller{BREWPILOT_FIRMWARE_VERSION};
    Work work;
    bool working = false;
    bool wifi = false;
    bool internet = false;
    bool manual = false;
    uint64_t checkAfter = 0;
    bool retry = false;
    uint32_t issuedBrokerEpoch = 0;
    std::string mqttTicket;
    std::string lanTicket;
    int64_t lanExpiresAt = 0;
    std::string requestId;

    void syncBroker()
    {
        const auto epoch = brokerEpoch.load();
        if (issuedBrokerEpoch != epoch)
        {
            issuedBrokerEpoch = epoch;
            mqttTicket.clear();
            manual = false;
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
        auto install = controller.requestInstall(internet, admission.valid() && releaseHeapAvailable());
        if (!install)
            return false;
        requestId = mqtt ? std::string{} : ticket;
        work.install = std::move(install);
        work.admission = admission;
        mqttTicket.clear();
        lanTicket.clear();
        return true;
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

    void collect(uint64_t now)
    {
        if (work.done)
        {
            if (work.install)
            {
                controller.finishInstall(work.outcome);
                work.install.reset();
            }
            else
            {
                internet = work.scan.has_value() && work.admission.wifi == wifiEpoch;
                controller.finishCheck(internet ? &*work.scan : nullptr);
                retry = !internet;
                checkAfter = now + secondsPerGitHubRequest * std::max(1u, work.requests);
                work.scan.reset();
            }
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

void setMachineReady(bool ready, bool bootConfirmed)
{
    confirmedBoot = bootConfirmed;
    ready = ready && bootConfirmed;
    if (bool(readiness.load() & 1) == ready)
        ++readiness;
}

void resetMqtt() { ++brokerEpoch; }

void mqttCommand(std::string_view key, std::string_view payload)
{
    auto &updates = service();
    std::lock_guard lock(updates.lock);
    updates.syncBroker();
    const auto action = homeAssistant::firmware::command(key, payload, false, updates.mqttTicket);
    if (action == Command::Install)
        updates.claim(payload, true);
    else if (action == Command::Check)
        updates.manual = true;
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
    const bool settled = !(readiness.load() & 1) && releaseHeapAvailable();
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

void poll(bool wifi, uint64_t seconds, firmware_releases::AttachTrust trust)
{
    auto &updates = service();
    std::lock_guard lock(updates.lock);
    updates.syncBroker();
    if (updates.wifi && !wifi)
    {
        ++wifiEpoch;
        updates.internet = false;
        updates.mqttTicket.clear();
        updates.lanTicket.clear();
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
        if (updates.work.admission.valid())
            updates.launch();
        else
        {
            updates.controller.finishInstall(ota::Result::Busy);
            updates.work.install.reset();
        }
    }
    else if (wifi && seconds >= updates.checkAfter && !(readiness.load() & 1) && releaseHeapAvailable())
    {
        if (updates.controller.beginCheck(seconds, true, updates.manual || updates.retry))
        {
            updates.work.admission = {readiness.load(), wifiEpoch.load(), std::nullopt};
            updates.work.requests = 0;
            updates.mqttTicket.clear();
            updates.lanTicket.clear();
            updates.manual = false;
            updates.launch();
        }
    }
}

Publication mqttStatus()
{
    auto &updates = service();
    std::lock_guard lock(updates.lock);
    updates.syncBroker();
    const bool settled = !(readiness.load() & 1) && releaseHeapAvailable();
    if (!updates.controller.ready(updates.internet, settled))
        updates.mqttTicket.clear();
    else if (updates.mqttTicket.empty())
        updates.mqttTicket = freshTicket();
    return {updates.controller.stateJson(), updates.controller.attributesJson(updates.internet, settled), updates.mqttTicket};
}
} // namespace releaseService
