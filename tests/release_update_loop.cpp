#include "ota/ReleaseService.h"
#include "ota/FirmwareUpdate.h"
#include "ota/HttpsGet.h"
#include "ota/Manifest.h"
#include "config/BuildIdentity.h"
#include <Arduino.h>
#include <Preferences.h>
#include <esp_bt.h>
#include <esp_heap_caps.h>
#include <esp_http_client.h>
#include <esp_transport.h>
#include <freertos/task.h>

#include <algorithm>
#include <cassert>
#include <cstring>
#include <deque>
#include <thread>
#include <utility>
#include <vector>

namespace
{
struct Reply
{
    int status;
    int64_t length;
    std::string body;
    std::string location{};
};
std::deque<Reply> replies;
std::vector<std::string> requested;
size_t offset;
FakeTask task;
void *argument;
unsigned downloads;
bool failTask;
bool progressLocked;
bool samplingBeforePreparationWrite;
bool busyBeforePreparationWrite;
ota::Result result = ota::Result::Timeout;
ota::Progress progress{};
constexpr auto root = "https://github.com/niklasarnitz/brewpilot/releases/download/fw-v1.1.0/";
constexpr auto taggedManifest = "https://github.com/niklasarnitz/brewpilot/releases/download/fw-v1.1.0/firmware.json";
const std::string storageUrl = "https://release-assets.githubusercontent.com/a?x=" + std::string(1100, 's');

std::string imageName(std::string_view machine, std::string_view pcb, std::string_view tag)
{
    return std::string("BrewPilot-").append(machine).append("-pcb-").append(pcb).append("-").append(tag).append(".bin");
}

std::string manifestFor(std::string_view tag, const std::string &name, const std::string &size = "1024",
                        const std::string &signature = std::string(128, 'a'))
{
    return std::string(R"({"tag":")").append(tag).append(R"(","notes":"Release notes","images":{")").append(name) +
           R"(":{"size":)" + size + R"(,"signature":")" + signature + R"("}}})";
}

std::string withHistory(std::string current, const std::string &history)
{
    current.pop_back();
    return current + R"(,"releases":[)" + history + "]}";
}

const std::string image = imageName(build::machine, "0.3", "fw-v1.1.0");
const std::string compatible = manifestFor("fw-v1.1.0", image, "1024", [] {
    std::string digits;
    for (int i = 0; i < 64; ++i) digits += "5a";
    return digits;
}());
const std::string upToDate = manifestFor("fw-v1.0.0", imageName(build::machine, "0.3", "fw-v1.0.0"));

// Follows the two redirects GitHub sends for releases/latest/download.
void testHttpsGet()
{
    using ota::Result;
    const auto attempt = [&](std::deque<Reply> answers) {
        replies = std::move(answers);
        const auto opened = ota::HttpsGet(ota::manifestUrl, esp_crt_bundle_attach).open();
        assert(replies.empty());
        return opened;
    };
    {
        replies = {{302, 0, {}, taggedManifest}, {307, 0, {}, storageUrl}, {200, 5, "hello"}};
        ota::HttpsGet get(ota::manifestUrl, esp_crt_bundle_attach);
        requested.clear();
        assert(get.open() == Result::None && get.length() == 5);
        assert((requested == std::vector<std::string>{ota::manifestUrl, taggedManifest, storageUrl}));
        char buffer[8];
        assert(get.read(buffer, sizeof(buffer)) == 5 && get.complete() && get.read(buffer, sizeof(buffer)) == 0);
    }
    assert(fake::httpCleanups == fake::httpClients);
    fake::httpInitFails = true;
    assert(attempt({}) == Result::Disconnected);
    fake::httpInitFails = false;
    fake::httpHeaderResult = -1;
    assert(attempt({}) == Result::Disconnected);
    fake::httpHeaderResult = ESP_OK;
    fake::httpOpenResult = -1;
    assert(attempt({}) == Result::Disconnected);
    fake::httpOpenResult = ESP_ERR_HTTP_EAGAIN;
    fake::onDelay = [] { fake::httpOpenResult = ESP_OK; };
    const int opens = fake::httpOpens;
    assert(attempt({{200, 5, "hello"}}) == Result::None && fake::httpOpens == opens + 2);
    fake::onDelay = nullptr;
    assert(attempt({{200, -1, {}}}) == Result::Disconnected);
    assert(attempt({{200, -ESP_ERR_HTTP_EAGAIN, {}}}) == Result::Timeout);
    for (const int status : {301, 403, 404, 500})
        assert(attempt({{status, 0, {}, storageUrl}}) == Result::BadRequest);
    for (const auto &location : {std::string{}, std::string("http://localhost/x"), "https://" + std::string(4089, 'x')})
        assert(attempt({{302, 0, {}, location}}) == Result::BadRequest);
    assert(attempt({{302, 0, {}, taggedManifest}, {302, 0, {}, storageUrl}, {302, 0, {}, storageUrl}}) == Result::BadRequest);
    for (const uint32_t elapsed : {14999u, 15000u})
    {
        replies = {{200, 5, "hello"}};
        ota::HttpsGet get(ota::manifestUrl, esp_crt_bundle_attach);
        assert(get.open(fake::now - elapsed, 15000) == (elapsed < 15000 ? Result::None : Result::Timeout));
    }
}

void testManifest()
{
    using ota::parseManifest;
    std::optional<ota::Release> newer;
    const auto parse = [&](const std::string &json, std::string_view version = "v1.9.8", uint32_t capacity = 4096,
                           std::string_view machine = "rancilio-s27", std::string_view pcb = "0.3") {
        return parseManifest(json, {version, machine, pcb, capacity}, newer);
    };
    const auto offers = [&](std::string_view tag, std::string_view version = "v1.9.8") {
        assert(parse(manifestFor(tag, imageName("rancilio-s27", "0.3", tag)), version));
        return newer.has_value();
    };
    // Versions compare by number. Only a stable firmware tag counts.
    assert(offers("fw-v1.9.10") && offers("fw-v1.10.0") && offers("fw-v2.0.0"));
    for (const auto *tag : {"fw-v1.9.8", "fw-v1.8.99", "v8.0.0", "fw-v8.0", "fw-v8..2", "fw-v8.01.2", "fw-v8.0.2.1", "fw-v8.0.2+build",
                           "fw-v7.0.0-rc.1", "fw-v4294967296.0.0", "fw-v8.0.2-11-g20f2aed"})
        assert(!offers(tag));
    // A describe stamp keeps its stable base. Anything else cannot prove an upgrade.
    for (const auto *stamp : {"v1.10.0", "v1.10.0-dirty", "v1.10.0-13-g20f2aed", "v1.10.0-13-g20f2aed-dirty"})
        assert(!offers("fw-v1.10.0", stamp) && !offers("fw-v1.9.99", stamp) && offers("fw-v1.10.1", stamp));
    for (const auto *stamp : {"", "20f2aed", "20f2aed-dirty", "unknown", "v1.10.0-rc.1", "v1.10.0garbage", "v1.10.0-13",
                             "v1.10.0-13-x20f2aed", "v1.10.0-13-g", "v1.10.0-13-g20f2aed-typo"})
        assert(!offers("fw-v8.0.0", stamp));

    const auto name = imageName("rancilio-s27", "0.3", "fw-v2.0.0");
    std::string signature(128, '0');
    signature.replace(0, 4, "0f1a");
    assert(parse(manifestFor("fw-v2.0.0", name, "352", signature), "v1.0.0", 352));
    assert(newer && newer->tag == "fw-v2.0.0" && newer->notes == "Release notes" && newer->imageSize == 352 &&
           newer->imageUrl == "https://github.com/niklasarnitz/brewpilot/releases/download/fw-v2.0.0/" + name &&
           newer->signature[0] == 0x0f && newer->signature[1] == 0x1a && newer->signature[2] == 0);
    assert(parse(manifestFor("fw-v2.0.0", name, "352"), "v1.0.0", 351) && !newer); // One byte above the slot.
    for (const auto &[machine, pcb] : {std::pair{"la-cimbali-m29-select", "0.3"}, std::pair{"rancilio-s27", "0.30"}})
        assert(parse(manifestFor("fw-v2.0.0", name), "v1.0.0", 4096, machine, pcb) && !newer);

    auto v2 = manifestFor("fw-v2.0.0", name, "352", signature);
    v2.replace(v2.find("Release notes"), std::strlen("Release notes"), "Older PCB notes");
    const auto v3Dropped = manifestFor("fw-v3.0.0", imageName("rancilio-s27", "0.4", "fw-v3.0.0"));
    assert(parse(withHistory(v3Dropped, v2), "v1.0.0", 352));
    assert(newer && newer->tag == "fw-v2.0.0" && newer->notes == "Older PCB notes" &&
           newer->signature[0] == 0x0f && newer->imageSize == 352 &&
           newer->imageUrl == "https://github.com/niklasarnitz/brewpilot/releases/download/fw-v2.0.0/" + name);
    assert(parse(withHistory(v3Dropped, v2), "v2.0.0", 352) && !newer);
    const auto v3 = manifestFor("fw-v3.0.0", imageName("rancilio-s27", "0.3", "fw-v3.0.0"), "1024");
    assert(parse(withHistory(v3, v2), "v1.0.0", 352) && newer && newer->tag == "fw-v2.0.0");
    assert(parse(withHistory(v3, v2), "v1.0.0", 1024) && newer && newer->tag == "fw-v3.0.0");
    assert(parse(withHistory(v3Dropped, v2 + "," + v3), "v1.0.0", 1024) && newer && newer->tag == "fw-v3.0.0");
    assert(parse(withHistory(v3Dropped, v3 + "," + v2), "v1.0.0", 1024) && newer && newer->tag == "fw-v3.0.0");
    assert(!parse(withHistory(v3, v2 + ",null"), "v1.0.0") && !newer);
    for (const auto *wrongHistory : {"{}", "null", "[{}]"})
        assert(!parse(v3.substr(0, v3.size() - 1) + R"(,"releases":)" + wrongHistory + "}", "v1.0.0") && !newer);
    assert(parse(withHistory(v3, ""), "v1.0.0", 1024) && newer && newer->tag == "fw-v3.0.0");

    for (const auto *size : {"351", "4294967296", "352.5", "\"352\"", "null"})
        assert(!parse(manifestFor("fw-v2.0.0", name, size)) && !newer);
    for (const auto &wrong : {std::string(126, 'a'), std::string(130, 'a'), std::string(128, 'A'), std::string(128, 'g')})
        assert(!parse(manifestFor("fw-v2.0.0", name, "352", wrong)) && !newer);
    auto unsignedImage = manifestFor("fw-v2.0.0", name, "352", "");
    unsignedImage.replace(unsignedImage.find(R"("signature":"")"), 14, R"("signature":null)");
    assert(!parse(unsignedImage) && !newer);
    for (const auto *malformed : {"", "[]", "not JSON", R"({"tag":"fw-v2.0.0"})", R"({"tag":2,"notes":"","images":{}})",
                                  R"({"tag":"fw-v2.0.0","notes":null,"images":{}})", R"({"tag":"fw-v2.0.0","notes":"","images":[]})",
                                  R"({"tag":"fw-v2.0.0","notes":"","images":{}}x)"})
        assert(!parse(malformed) && !newer);
}

void poll(bool online = true, bool clock = true) { releaseService::poll(online, clock, esp_crt_bundle_attach); }

void runWorker(bool online = true)
{
    assert(task);
    unsigned passes = 0;
    fake::onDelay = [&] {
        assert(++passes < 8);
        const auto writes = testBlobWrites;
        if (busyBeforePreparationWrite)
            releaseService::setMachineReady(UpdateReadiness::Blocked, true);
        releaseService::persist(false, false);
        assert(testBlobWrites == writes); // Neither a live pour nor a safety fill can write the record.
        if (samplingBeforePreparationWrite && passes == 1)
        {
            releaseService::persist(true, true);
            assert(testBlobWrites == writes); // Prepared also waits for a settled sample.
            releaseService::setMachineReady(UpdateReadiness::Ready, true);
        }
        if (downloads && result == ota::Result::Installed)
        {
            assert(!releaseService::directRestartAllowed());
            releaseService::persist(false, true); // OTA still owns controls; the water outputs are off.
        }
        else
            releaseService::persist(true, true);
    };
    std::exchange(task, nullptr)(argument);
    fake::onDelay = nullptr;
    assert(replies.empty());
    poll(online);
}

// The next check reads this manifest.
void serve(std::string body) { replies = {{302, 0, {}, taggedManifest}, {200, 0, std::move(body)}}; }

std::string ticket()
{
    const auto offered = releaseService::mqttStatus().ticket;
    assert(offered.size() == releaseService::ticketSize);
    return offered;
}

bool statusContains(const std::string &payload)
{
    const auto status = releaseService::mqttStatus();
    return status.state.find(payload) != std::string::npos || status.attributes.find(payload) != std::string::npos;
}
bool haContains(const std::string &payload) { return releaseService::mqttStatus().attributes.find(payload) != std::string::npos; }

bool install(const std::string &offered)
{
    releaseService::mqttInstall(offered);
    return haContains(R"("command_status":"accepted")");
}
} // namespace

int xTaskCreatePinnedToCore(FakeTask launch, const char *, int stack, void *data, int priority, void *, int core)
{
    assert(!task && stack == 8192 && priority == 1 && core == 0);
    if (failTask)
        return 0;
    task = launch;
    argument = data;
    return 1;
}

bool firmwareUpdate::tryProgress(ota::Progress &snapshot)
{
    if (progressLocked)
        return false;
    snapshot = progress;
    return true;
}
uint32_t firmwareUpdate::slotCapacity() { return 1024; }

ota::Result firmwareUpdate::download(const char *url, uint32_t size,
                                     const std::array<uint8_t, ota::Verifier::signatureSize> &signature,
                                     ota::AttachTrust trust)
{
    assert(!task && url == root + image && size == 1024 && trust == esp_crt_bundle_attach);
    assert(std::all_of(signature.begin(), signature.end(), [](uint8_t byte) { return byte == 0x5a; }));
    ++downloads;
    progressLocked = true;
    poll();
    progressLocked = false;
    progress = {ota::Phase::Idle, ota::Result::Timeout, 900, size, true};
    poll();
    assert(statusContains(R"("update_percentage":0)")); // Do not mistake stale Idle for progress.
    progress = {ota::Phase::Receiving, ota::Result::None, 900, size, false};
    poll();
    assert(statusContains(R"("update_percentage":0)")); // BLE belongs to another request.
    progress.direct = true;
    progress.size = size - 1;
    poll();
    assert(statusContains(R"("update_percentage":0)"));
    progress.size = size;
    poll();
    assert(statusContains(R"("update_percentage":87)"));
    return result;
}

int main(int argc, char **argv)
{
    releaseService::persist(true, true); // Machine loop can precede any network or NVS access here.
    const std::string_view scenario = argc > 1 ? argv[1] : "";
    if (argc > 1 && argv[1][0] != '+')
    {
        bool recorded = false;
        if (argc == 4)
        {
            // Seed the single NVS blob as seen after power loss. A fresh process
            // runs the real status serializer and never sees old RAM or tickets.
            std::string record(35, '\0');
            record[0] = char(argv[1][0] - '0');
            record.replace(1, std::strlen(argv[2]), argv[2]);
            if (record[0] == 9)
            {
                record[0] = 2;
                record.back() = 'x';
            }
            if (record[0] == 8)
                record.pop_back();
            Preferences store;
            assert(store.begin("brewpilot", false));
            assert(store.putBytes("OTA_ATTEMPT", record.data(), record.size()) == record.size());
            recorded = std::string_view(argv[3]) != "none";
        }
        testFailOpen = std::string_view(argv[1]) == "closed";
        releaseService::begin();
        testFailOpen = false;
        assert(!releaseService::installing() && !releaseService::takeInstallFailure());
        assert(statusContains(R"("installed_version":")" BREWPILOT_FIRMWARE_VERSION "\""));
        assert(statusContains(R"("update_percentage":null)"));
        if (recorded && argv[1][0] <= '2')
        {
            const auto writes = testBlobWrites;
            releaseService::persist(true, true);
            assert(testBlobWrites == writes && haContains(R"("boot_outcome":"pending")"));
        }
        releaseService::setMachineReady(UpdateReadiness::Ready, true);
        if (recorded)
        {
            if (argv[1][0] <= '2')
                assert(haContains(R"("boot_outcome":"pending")"));
            poll(false);
            if (argv[1][0] <= '2')
            {
                const auto writes = testBlobWrites;
                releaseService::persist(false, false);
                assert(testBlobWrites == writes && haContains(R"("boot_outcome":"pending")"));
                releaseService::persist(true, true);
                assert(testBlobWrites == writes + 1);
                const auto failure = releaseService::takeInstallFailure();
                assert(failure == (std::string_view(argv[3]) == "failed" ? std::optional(0) : std::nullopt));
            }
            assert(haContains(std::string(R"("boot_outcome":")") + argv[3] + '"'));
            assert(haContains(std::string(R"("boot_target":")") + argv[2] + '"'));
        }
        else
            assert(haContains(R"("boot_outcome":"none")"));
        return 0;
    }
    fake::httpHeaders = [] {
        assert(!replies.empty());
        const auto &reply = replies.front();
        const auto &config = fake::httpConfig;
        assert(config.disable_auto_redirect && config.crt_bundle_attach == esp_crt_bundle_attach);
        requested.emplace_back(config.url);
        assert(size_t(config.buffer_size_tx) > requested.back().size() && config.timeout_ms == int(ota::stallTimeoutMs));
        fake::httpLength = reply.length;
        fake::httpStatus = reply.status;
        esp_http_client_event_t other{0, nullptr, nullptr, config.user_data};
        config.event_handler(&other);
        other = {HTTP_EVENT_ON_HEADER, "Content-Length", "0", config.user_data};
        config.event_handler(&other);
        esp_http_client_event_t event{HTTP_EVENT_ON_HEADER, "location", reply.location.c_str(), config.user_data};
        config.event_handler(&event);
        offset = 0;
    };
    fake::httpRead = [](char *out, int capacity) {
        const auto &body = replies.front().body;
        const auto count = std::min<size_t>(capacity, body.size() - offset);
        std::memcpy(out, body.data() + offset, count);
        offset += count;
        return int(count);
    };
    // IDF reports network receipt independently of what's been drained by read().
    fake::httpComplete = [] { return true; };
    fake::httpCleanup = [] {
        if (!replies.empty())
            replies.pop_front();
    };
    using releaseService::mayStartBluetooth;
    using releaseService::takeInstallFailure;
    const auto readHeap = [](size_t free, size_t block) { fake::freeHeap = free * 1024; fake::largestBlock = block * 1024; };
    const auto seedRequest = [](std::string_view version) {
        std::string record(35, '\0');
        record[0] = 6;
        record.replace(1, version.size(), version);
        Preferences store;
        assert(store.begin("brewpilot", false) && store.putBytes("OTA_ATTEMPT", record.data(), record.size()) == record.size());
    };

    if (scenario == "+no-wifi")
    {
        releaseService::begin();
        assert(releaseService::checking() && !mayStartBluetooth(0));
        releaseService::skipCheck();
        assert(!releaseService::checking() && mayStartBluetooth(0));
        releaseService::skipCheck();
        assert(!releaseService::checking());
        poll();
        assert(!task); // Bluetooth has the memory now.
        return 0;
    }
    if (scenario == "+slow-start")
    {
        releaseService::begin();
        poll(false);
        poll(true, false); // No clock, so no certificate check.
        readHeap(73, 50);
        poll();
        readHeap(100, 19);
        poll();
        readHeap(100, 50);
        assert(!task && !mayStartBluetooth(14));
        assert(mayStartBluetooth(15) && !releaseService::checking());
        poll();
        assert(!task && !statusContains("latest_version"));
        return 0;
    }
    if (scenario == "+failed-check")
    {
        releaseService::begin();
        failTask = true;
        poll();
        failTask = false;
        assert(!mayStartBluetooth(500)); // Never while a check holds the memory.
        poll();
        assert(mayStartBluetooth(2) && !task && haContains(R"("check_status":"transport")") && !statusContains("latest_version"));
        poll();
        assert(!task && !takeInstallFailure()); // One check per start.
        return 0;
    }
    if (scenario == "+broken-manifest" || scenario == "+big-manifest" || scenario == "+lost-manifest" || scenario == "+cut-manifest" ||
        scenario == "+refused-manifest" || scenario == "+wifi-lost")
    {
        releaseService::begin();
        poll();
        auto body = compatible;
        if (scenario == "+broken-manifest")
            body = "not JSON";
        if (scenario == "+big-manifest")
            body += std::string(8193 - compatible.size(), ' ');
        if (scenario == "+lost-manifest")
        {
            // The redirect, the headers and all reads share 15 seconds, also across the millis() rollover.
            fake::now = UINT32_MAX - 5000;
            fake::httpHeaders = [headers = fake::httpHeaders] {
                assert(fake::httpTimeout == (replies.size() == 2 ? 15000 : 9000));
                headers();
                fake::now += 6000;
            };
            fake::transportRead = [](int timeout) {
                assert(timeout == (offset ? 1000 : 3000));
                fake::now += offset ? 1000 : 2000;
                return offset++ ? ERR_TCP_TRANSPORT_CONNECTION_TIMEOUT : 1;
            };
            fake::httpRead = [](char *out, int) {
                *out = '{';
                return __wrap_esp_transport_read(nullptr, out, 1, 30000) == 1 ? 1 : -ESP_ERR_HTTP_EAGAIN;
            };
        }
        if (scenario == "+cut-manifest")
            fake::httpComplete = [] { return false; };
        if (scenario == "+wifi-lost")
            poll(false);
        serve(body);
        if (scenario == "+refused-manifest")
            replies = {{404, 0, {}}};
        runWorker();
        assert(scenario != "+lost-manifest" || (offset == 2 && fake::now == 9999)); // Exactly 15 seconds.
        const bool format = scenario == "+broken-manifest" || scenario == "+big-manifest";
        assert(haContains(format ? R"("check_status":"format")" : R"("check_status":"transport")"));
        assert(statusContains(R"("check_failed":true)") && !statusContains("latest_version") && mayStartBluetooth(1));
        assert(releaseService::mqttStatus().ticket.empty());
        return 0;
    }
    if (scenario == "+failed-begin")
    {
        // A request that cannot be used up must not install, or a crash would repeat it at every start.
        seedRequest("v1.1.0");
        testFailWriteKey = "OTA_ATTEMPT";
        releaseService::begin();
        testFailWriteKey.clear();
        assert(!releaseService::installing() && !fake::bluetoothReleased && takeInstallFailure() == 7);
        return 0;
    }
    if (scenario == "+bluetooth-kept")
    {
        // Bluetooth still has its memory, so it can start after a failure without another restart.
        seedRequest("v1.1.0");
        fake::bluetoothReleaseFails = true;
        releaseService::begin();
        assert(releaseService::installing() && !mayStartBluetooth(179) && mayStartBluetooth(180));
        assert(takeInstallFailure() == 4);
        releaseService::persist(true, true);
        assert(!fake::restarted && testBlobs.at("OTA_ATTEMPT")[0] == 3);
        return 0;
    }
    if (scenario.substr(0, 9) == "+install-")
    {
        const auto kind = scenario.substr(9);
        seedRequest(kind == "other" ? "v1.0.9" : "v1.1.0");
        releaseService::begin();
        assert(testBlobs.at("OTA_ATTEMPT").substr(0, 7) == (kind == "other" ? "\x01v1.0.9" : "\x01v1.1.0"));
        assert(fake::bluetoothReleased && releaseService::installing() && releaseService::checking() && !mayStartBluetooth(179));
        assert(haContains(R"("boot_outcome":"pending")"));
        releaseService::skipCheck();
        assert(releaseService::checking());
        const auto failed = [&](int reason) {
            // Bluetooth's memory is gone until the restart, which waits for the log entry and an idle machine.
            assert(!releaseService::installing() && !mayStartBluetooth(1));
            if (const auto offered = releaseService::mqttStatus().ticket; !offered.empty())
            {
                releaseService::setMachineReady(UpdateReadiness::Ready, true);
                assert(!install(offered) && haContains(R"("command_status":"busy")")); // The restart would drop it.
            }
            releaseService::persist(true, true);
            assert(!fake::restarted && takeInstallFailure() == reason && !takeInstallFailure());
            assert(haContains(R"("boot_outcome":"failed")") && releaseService::directRestartAllowed());
            // Saved, so the next start doesn't report it again.
            releaseService::persist(false, true);
            releaseService::persist(true, false);
            assert(!fake::restarted);
            releaseService::persist(true, true);
            assert(fake::restarted && testBlobs.at("OTA_ATTEMPT")[0] == 3);
            poll();
            assert(!task);
        };
        if (kind == "no-wifi")
        {
            assert(!mayStartBluetooth(180) && !releaseService::checking());
            failed(4);
            return 0;
        }
        releaseService::persist(true, true);
        assert(testBlobs.at("OTA_ATTEMPT")[0] == 1); // Not an old attempt to reconcile.
        poll();
        assert(releaseService::checking() && !mayStartBluetooth(1000)); // The check runs past any time limit.
        serve(kind == "no-offer" ? upToDate : compatible);
        runWorker();
        assert(!releaseService::checking());
        if (kind == "no-offer" || kind == "other")
        {
            failed(kind == "other" ? 2 : 5);
            return 0;
        }
        // The broker can connect now. The progress starts at zero, and nothing offers a second install.
        assert(statusContains(R"("phase":"installing")") && statusContains(R"("update_percentage":0)"));
        assert(releaseService::mqttStatus().ticket.empty() && !task);
        releaseService::resetMqtt();
        releaseService::setMachineReady(UpdateReadiness::Blocked, true); // The boiler fills first.
        poll();
        releaseService::setMachineReady(UpdateReadiness::Ready, false);
        poll();
        releaseService::setMachineReady(UpdateReadiness::Sampling, true);
        poll();
        assert(!task);
        if (kind == "never-ready")
        {
            assert(!mayStartBluetooth(179) && releaseService::installing() && !mayStartBluetooth(180));
            failed(4);
            return 0;
        }
        releaseService::setMachineReady(UpdateReadiness::Ready, true);
        readHeap(95, 26);
        poll();
        assert(!task);
        readHeap(96, 26);
        poll();
        assert(task && !mayStartBluetooth(1000));
        if (kind == "busy")
        {
            releaseService::setMachineReady(UpdateReadiness::Blocked, true);
            runWorker();
            assert(!downloads);
            failed(1);
        }
        else if (kind == "wifi-lost")
        {
            poll(false);
            runWorker();
            assert(!downloads);
            failed(5);
        }
        else if (kind == "busy-write")
        {
            busyBeforePreparationWrite = true;
            runWorker();
            assert(!downloads);
            failed(1);
        }
        else if (kind == "flash-error")
        {
            testFailWriteKey = "OTA_ATTEMPT";
            runWorker();
            testFailWriteKey.clear();
            assert(!downloads);
            failed(7);
        }
        else if (kind == "contended")
        {
            testBeforeFlashCommit = [](const char *key) {
                if (std::string_view(key) == "OTA_ATTEMPT")
                {
                    std::thread contended([] { releaseService::persist(true, true); });
                    contended.join(); // A held service lock must never make the control loop wait.
                    releaseService::setMachineReady(UpdateReadiness::Blocked, true);
                }
            };
            runWorker();
            testBeforeFlashCommit = nullptr;
            assert(!downloads);
            failed(1);
        }
        else if (kind == "timeout")
        {
            releaseService::setMachineReady(UpdateReadiness::Sampling, true);
            samplingBeforePreparationWrite = true;
            runWorker();
            assert(downloads == 1 && statusContains(R"("update_percentage":null)") && statusContains(R"("install_result":4)"));
            failed(4);
            ticket(); // Only a new request can try again.
        }
        else
        {
            assert(kind == "ok");
            result = ota::Result::Installed;
            runWorker();
            assert(downloads == 1 && statusContains(R"("phase":"restarting")") && statusContains(R"("update_percentage":100)"));
            assert(releaseService::directRestartAllowed() && releaseService::installing() && !mayStartBluetooth(1000));
            assert(haContains(R"("boot_outcome":"pending")") && haContains(R"("boot_target":"v1.1.0")") && !takeInstallFailure());
            assert(testBlobs.at("OTA_ATTEMPT").substr(0, 7) == "\x02v1.1.0");
        }
        return 0;
    }
    assert(scenario.empty());

    testHttpsGet();
    testManifest();

    releaseService::begin();
    assert(!releaseService::installing() && !mayStartBluetooth(1));
    poll(false);
    assert(!task && releaseService::mqttStatus().ticket.empty() && !statusContains("latest_version"));
    releaseService::setMachineReady(UpdateReadiness::Blocked, false); // The check waits for no boiler and no boot confirmation.
    poll();
    assert(task && releaseService::checking() && !mayStartBluetooth(500) && statusContains(R"("phase":"checking")"));
    // The latest release dropped this PCB. The real check must offer the older asset and signature.
    serve(withHistory(manifestFor("fw-v3.0.0", imageName(build::machine, "0.4", "fw-v3.0.0")), compatible));
    runWorker();
    assert(!releaseService::checking() && mayStartBluetooth(1));
    assert(statusContains(R"("latest_version":"v1.1.0")") && statusContains(R"("ready":false)"));
    readHeap(48, 32); // Bluetooth runs. A request needs no memory.

    const auto notConfirmed = ticket();
    assert(notConfirmed == ticket() && !install(notConfirmed) && haContains(R"("command_status":"busy")"));
    assert(!install(notConfirmed) && haContains(R"("command_status":"stale")"));
    releaseService::setMachineReady(UpdateReadiness::Ready, true);
    assert(haContains(R"("ready":true)"));
    const auto old = ticket();
    releaseService::resetMqtt();
    assert(!install(old) && haContains(R"("command_status":"stale")"));

    // The restart is dropped when the machine is used first, and when flash fails.
    enum class Drop { InUse, WaterOn, Busy, NoStore, NoWrite };
    for (const auto drop : {Drop::InUse, Drop::WaterOn, Drop::Busy, Drop::NoStore, Drop::NoWrite})
    {
        const int reason = drop == Drop::NoStore || drop == Drop::NoWrite ? 7 : 1;
        const auto offered = ticket();
        assert(install(offered) && !install(offered) && releaseService::mqttStatus().ticket.empty());
        assert(statusContains(R"("update_percentage":0)"));
        if (drop == Drop::NoWrite)
            testFailWriteKey = "OTA_ATTEMPT";
        testFailOpen = drop == Drop::NoStore;
        releaseService::setMachineReady(drop == Drop::Busy ? UpdateReadiness::Blocked : UpdateReadiness::Ready, true);
        releaseService::persist(drop != Drop::InUse, drop != Drop::WaterOn);
        testFailWriteKey.clear();
        testFailOpen = false;
        releaseService::setMachineReady(UpdateReadiness::Ready, true);
        assert(!fake::restarted && !testBlobs.count("OTA_ATTEMPT") && takeInstallFailure() == reason);
        assert(statusContains(std::string(R"("install_result":)") + std::to_string(reason)) && statusContains(R"("update_percentage":null)"));
        poll();
        releaseService::persist(true, true);
        assert(!fake::restarted);
    }

    releaseService::setMachineReady(UpdateReadiness::Sampling, true); // The probe settles, the request waits for it.
    assert(install(ticket()));
    releaseService::persist(true, true);
    assert(!fake::restarted);
    releaseService::setMachineReady(UpdateReadiness::Ready, true);
    releaseService::persist(true, true);
    assert(fake::restarted && testBlobs.at("OTA_ATTEMPT").substr(0, 7) == "\x06v1.1.0" && !downloads && !task);
}
