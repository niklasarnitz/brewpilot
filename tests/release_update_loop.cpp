#include "ota/ReleaseService.h"
#include "ota/FirmwareUpdate.h"
#include "ota/HttpsGet.h"
#include "ota/Manifest.h"
#include "config/BuildIdentity.h"
#include <Arduino.h>
#include <Preferences.h>
#include <esp_heap_caps.h>
#include <esp_http_client.h>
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
bool reconnectWhenCheckCloses;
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

void poll(bool online = true, uint64_t now = 1) { releaseService::poll(online, now, esp_crt_bundle_attach); }

void runWorker(bool online = true, uint64_t now = 1)
{
    assert(task);
    unsigned passes = 0;
    fake::onDelay = [&] {
        assert(++passes < 8);
        const auto writes = testBlobWrites;
        if (busyBeforePreparationWrite)
            releaseService::setMachineReady(false, true);
        releaseService::persist(false, false);
        assert(testBlobWrites == writes); // Neither a live pour nor a safety fill can write the record.
        if (samplingBeforePreparationWrite && passes == 1)
        {
            releaseService::persist(true, true);
            assert(testBlobWrites == writes); // Prepared also waits for a settled sample.
            releaseService::setMachineReady(true, true);
        }
        if (result == ota::Result::Installed && testBlobs.at("OTA_ATTEMPT")[0] == 1)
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
    poll(online, now);
}

// The next check reads this manifest.
void serve(std::string body) { replies = {{302, 0, {}, taggedManifest}, {200, 0, std::move(body)}}; }

std::string ticket()
{
    const auto status = releaseService::lanStatus();
    assert(status.size() < 4096);
    const std::string marker = R"("ticket":")";
    const auto start = status.find(marker);
    assert(start != std::string::npos);
    return status.substr(start + marker.size(), releaseService::ticketSize);
}

bool statusContains(const std::string &payload) { return releaseService::lanStatus().find(payload) != std::string::npos; }
bool haContains(const std::string &payload) { return releaseService::mqttStatus().attributes.find(payload) != std::string::npos; }

unsigned long bootId()
{
    const auto status = releaseService::lanStatus();
    constexpr std::string_view marker = R"("boot_id":)";
    const auto start = status.find(marker);
    assert(start != std::string::npos);
    return std::stoul(status.substr(start + marker.size()));
}
} // namespace

int xTaskCreatePinnedToCore(FakeTask launch, const char *, int stack, void *data, int priority, void *, int core)
{
    assert(!task && stack == 12288 && priority == 1 && core == 0);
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
    if (argc > 1 && scenario != "lan-check" && scenario != "broken-manifest")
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
        poll(false);
        testFailOpen = false;
        assert(statusContains(R"("request_id":null)"));
        assert(statusContains(R"("boot_confirmed":false)") && bootId() <= UINT32_MAX);
        assert(statusContains(R"("installed_version":")" BREWPILOT_FIRMWARE_VERSION "\""));
        assert(statusContains(R"("update_percentage":null)"));
        if (recorded && argv[1][0] <= '2')
        {
            const auto writes = testBlobWrites;
            releaseService::persist(true, true);
            assert(testBlobWrites == writes && haContains(R"("boot_outcome":"pending")"));
        }
        releaseService::setMachineReady(true, true);
        if (recorded)
        {
            if (argv[1][0] <= '2')
                assert(haContains(R"("boot_outcome":"pending")"));
            assert(!statusContains("boot_outcome")); // HA evidence does not change the mobile contract.
            poll(false);
            if (argv[1][0] <= '2')
            {
                const auto writes = testBlobWrites;
                releaseService::persist(false, false);
                assert(testBlobWrites == writes && haContains(R"("boot_outcome":"pending")"));
                releaseService::persist(true, true);
                assert(testBlobWrites == writes + 1);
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
        if (reconnectWhenCheckCloses)
        {
            poll(false, 301);
            poll(true, 301);
        }
        if (!replies.empty())
            replies.pop_front();
    };
    if (scenario == "lan-check")
    {
        releaseService::setMachineReady(true, true);
        poll();
        serve(compatible);
        runWorker();
        releaseService::mqttInstall("stale-ticket");
        const auto haUnchanged = [] { assert(haContains(R"("command_status":"stale")")); };

        poll(true, 90);
        releaseService::lanCheck(); // Rejected while still on cooldown; never queued.
        haUnchanged();
        poll(true, 91);
        assert(!task);

        releaseService::mqttCheck();
        releaseService::resetMqtt();
        poll(true, 92);
        assert(!task); // The same broker reset still cancels an MQTT-only request.

        releaseService::mqttCheck();
        releaseService::lanCheck();
        releaseService::resetMqtt();
        haUnchanged(); // A status read can observe the reset before the network poll.
        poll(true, 93);
        assert(task && statusContains(R"("phase":"checking")"));
        haUnchanged();
        releaseService::lanCheck(); // A rejected LAN request must not report HA busy.
        haUnchanged();
        serve(upToDate);
        runWorker(true, 93);
        assert(statusContains(R"("latest_version":"v1.0.0")") && !statusContains("command_status"));
        poll(true, 183);
        assert(!task);
        return 0;
    }

    if (scenario == "broken-manifest")
    {
        releaseService::setMachineReady(true, true);
        uint64_t now = 0;
        const auto check = [&now](std::string body) {
            for (unsigned waited = 0; !task; ++waited)
            {
                assert(waited < 100000);
                poll(true, ++now);
            }
            serve(std::move(body));
            runWorker(true, now);
            return releaseService::mqttStatus().attributes;
        };
        const auto padded = [](size_t size) { return compatible + std::string(size - compatible.size(), ' '); };
        const auto read = fake::httpRead;
        fake::httpRead = [](char *, int) { return -1; };
        assert(check(compatible).find(R"("check_status":"transport")") != std::string::npos);
        fake::httpRead = read;
        fake::httpComplete = [] { return false; }; // The connection closed early.
        assert(check(compatible).find(R"("check_status":"transport")") != std::string::npos);
        fake::httpComplete = [] { return true; };
        assert(check(padded(8193)).find(R"("check_status":"format")") != std::string::npos);
        assert(statusContains(R"("latest_version":"v1.0.0")") && statusContains(R"("check_failed":true)")); // Still the installed one.
        check(padded(8192));
        assert(statusContains(R"("latest_version":"v1.1.0")") && statusContains(R"("check_failed":false)"));
        return 0;
    }

    testHttpsGet();
    testManifest();

    poll(false);
    const auto initialBoot = bootId();
    assert(!task && statusContains(R"("ticket":null)"));
    releaseService::setMachineReady(true, false);
    poll();
    assert(!task && statusContains(R"("boot_confirmed":false)") && releaseService::mqttStatus().ticket.empty());
    releaseService::setMachineReady(false, true);
    poll();
    assert(!task);
    releaseService::setMachineReady(true, true);
    fake::freeHeap = 48 * 1024;
    poll();
    assert(!task && statusContains(R"("boot_confirmed":true)") && releaseService::mqttStatus().ticket.empty());
    fake::freeHeap = 100 * 1024;
    fake::largestBlock = 32 * 1024;
    poll();
    assert(!task);
    fake::largestBlock = 50 * 1024;
    poll();
    releaseService::mqttCheck();
    assert(haContains(R"("command_status":"busy")"));
    // The latest release dropped this PCB. The real check and install must use the older asset and signature.
    serve(withHistory(manifestFor("fw-v3.0.0", imageName(build::machine, "0.4", "fw-v3.0.0")), compatible));
    runWorker();
    assert(statusContains(R"("latest_version":"v1.1.0")") && statusContains(R"("ready":true)"));
    releaseService::setMachineReady(true, true); // Stable samples from the machine loop do not change the epoch.
    const auto busy = ticket();
    releaseService::setMachineReady(false, true);
    assert(!releaseService::lanInstall(busy));
    releaseService::setMachineReady(true, true);
    const auto beforeSample = ticket();
    releaseService::setMachineReady(true, true, true);
    assert(!releaseService::lanInstall(beforeSample)); // The ticket was issued before the probe began settling.
    releaseService::setMachineReady(true, true);
    const auto previous = ticket();
    assert(previous == ticket());
    fake::now += 60000;
    const auto fresh = ticket();
    assert(previous != fresh && !releaseService::lanInstall(previous));
    const auto oldMqtt = releaseService::mqttStatus().ticket;
    assert(oldMqtt != fresh && oldMqtt == releaseService::mqttStatus().ticket);
    releaseService::setMachineReady(false, true);
    assert(releaseService::mqttStatus().ticket == oldMqtt && haContains(R"("ready":false)"));
    releaseService::setMachineReady(true, true);
    fake::largestBlock = 32 * 1024;
    assert(releaseService::mqttStatus().ticket == oldMqtt && haContains(R"("ready":false)"));
    fake::largestBlock = 50 * 1024;
    releaseService::resetMqtt();
    releaseService::mqttInstall(oldMqtt);
    assert(!task && statusContains(R"("request_id":null)"));

    // Concurrent brokers and clients share one slot, regardless of who wins the mutex.
    const auto ha = releaseService::mqttStatus().ticket;
    bool admitted = false;
    std::thread mqtt([&] { releaseService::mqttInstall(ha); });
    std::thread lan([&] { admitted = releaseService::lanInstall(fresh); });
    mqtt.join();
    lan.join();
    assert(!releaseService::lanInstall(fresh) && releaseService::mqttStatus().ticket.empty());
    if (admitted)
        assert(statusContains(R"("request_id":")" + fresh + "\""));
    else
        assert(statusContains(R"("request_id":null)"));
    releaseService::setMachineReady(false, true);
    releaseService::setMachineReady(true, true);
    poll();
    assert(!task && !downloads && statusContains(R"("install_result":1)"));

    const auto lostResponse = ticket();
    assert(releaseService::lanInstall(lostResponse));
    assert(statusContains(R"("request_id":")" + lostResponse + "\"") && !releaseService::lanInstall(lostResponse));
    releaseService::mqttCheck();
    assert(haContains(R"("command_status":"busy")"));
    poll();
    poll(false);
    runWorker();
    assert(!downloads && statusContains(R"("install_result":5)"));
    poll(true, 91);
    serve(compatible); // The reconnect refreshes the offer.
    runWorker(true, 91);
    const auto rejected = ticket();
    releaseService::setMachineReady(false, true);
    assert(!releaseService::lanInstall(rejected) && statusContains(R"("install_result":5)"));
    const auto busyMqtt = releaseService::mqttStatus().ticket;
    releaseService::mqttInstall(busyMqtt);
    assert(haContains(R"("command_status":"busy")") && haContains(R"("install_result":5)"));
    releaseService::setMachineReady(true, true);
    releaseService::mqttInstall(busyMqtt);
    assert(haContains(R"("command_status":"stale")") && !task);
    const auto lowHeap = ticket();
    fake::freeHeap = 48 * 1024;
    assert(!releaseService::lanInstall(lowHeap) && statusContains(R"("install_result":5)"));
    fake::freeHeap = 100 * 1024;

    releaseService::mqttInstall(releaseService::mqttStatus().ticket);
    poll();
    releaseService::resetMqtt();
    runWorker();
    assert(!downloads && statusContains(R"("install_result":5)"));

    assert(releaseService::lanInstall(ticket()));
    poll();
    fake::freeHeap = 48 * 1024;
    runWorker();
    fake::freeHeap = 100 * 1024;
    assert(!downloads && statusContains(R"("install_result":1)"));

    assert(releaseService::lanInstall(ticket()));
    poll();
    releaseService::setMachineReady(false, true);
    runWorker();
    assert(!downloads && statusContains(R"("install_result":1)"));
    releaseService::setMachineReady(true, true);

    assert(releaseService::lanInstall(ticket()));
    poll();
    busyBeforePreparationWrite = true;
    runWorker();
    busyBeforePreparationWrite = false;
    assert(!downloads && !testBlobs.count("OTA_ATTEMPT") && statusContains(R"("install_result":1)"));
    releaseService::setMachineReady(true, true);

    for (const bool namespaceUnavailable : {false, true})
    {
        assert(releaseService::lanInstall(ticket()));
        poll();
            testFailOpen = namespaceUnavailable;
        testFailWriteKey = namespaceUnavailable ? "" : "OTA_ATTEMPT";
        runWorker();
        testFailOpen = false;
        testFailWriteKey.clear();
        assert(!downloads && statusContains(R"("install_result":7)"));
    }

    assert(releaseService::lanInstall(ticket()));
    poll();
    testBeforeFlashCommit = [](const char *key) {
        if (std::string_view(key) == "OTA_ATTEMPT")
        {
            std::thread contended([] { releaseService::persist(true, true); });
            contended.join(); // A held service lock must never make the control loop wait.
            releaseService::setMachineReady(false, true);
        }
    };
    runWorker();
    testBeforeFlashCommit = nullptr;
    assert(!downloads && statusContains(R"("install_result":1)"));
    assert(haContains(R"("boot_outcome":"failed")"));
    releaseService::setMachineReady(true, true);

    assert(releaseService::lanInstall(ticket()));
    poll();
    releaseService::setMachineReady(true, true, true);
    samplingBeforePreparationWrite = true;
    runWorker();
    samplingBeforePreparationWrite = false;
    assert(downloads == 1 && statusContains(R"("install_result":4)") && statusContains(R"("update_percentage":null)"));
    const auto lastLanTicket = ticket();
    assert(releaseService::lanInstall(lastLanTicket));
    failTask = true;
    poll();
    poll();
    assert(!task && downloads == 1 && statusContains(R"("install_result":6)"));
    assert(haContains(R"("boot_outcome":"failed")")); // A failed launch cannot erase durable evidence.
    failTask = false;

    const auto preDisconnect = ticket();
    const auto preDisconnectMqtt = releaseService::mqttStatus().ticket;
    assert(releaseService::lanInstall(preDisconnect));
    poll();
    poll(false);
    assert(!releaseService::lanInstall(preDisconnect) && releaseService::mqttStatus().ticket.empty());
    runWorker(false);
    assert(downloads == 1 && statusContains(R"("install_result":5)"));
    poll(true, 180);
    assert(!task);
    poll(true, 181);
    replies = {{404, 0, {}}}; // Assets attach a few minutes after a release appears.
    runWorker(true, 181);
    assert(statusContains(R"("check_failed":true)") && haContains(R"("check_status":"transport")"));
    poll(true, 300);
    assert(!task);
    poll(true, 301);
    serve(compatible);
    reconnectWhenCheckCloses = true;
    runWorker(true, 301);
    reconnectWhenCheckCloses = false;
    assert(statusContains(R"("check_failed":true)") && statusContains(R"("ticket":null)"));
    releaseService::mqttCheck();
    assert(haContains(R"("command_status":"rate_limited")"));
    poll(true, 540);
    assert(!task);
    poll(true, 541);
    serve("not JSON");
    runWorker(true, 541);
    assert(haContains(R"("check_status":"format")") && statusContains(R"("latest_version":"v1.1.0")"));
    poll(true, 4140);
    assert(!task);
    poll(true, 4141);
    serve(compatible);
    runWorker(true, 4141);
    assert(!task);
    poll(true, 4231);
    releaseService::setMachineReady(false, true);
    releaseService::mqttCheck();
    assert(haContains(R"("command_status":"busy")"));
    releaseService::setMachineReady(true, true);
    poll(true, 4232);
    assert(!task);
    releaseService::mqttCheck();
    releaseService::setMachineReady(false, true);
    poll(true, 4233);
    releaseService::setMachineReady(true, true);
    poll(true, 4234);
    assert(!task);
    releaseService::mqttCheck();
    poll(true, 4235);
    assert(haContains(R"("command_status":"accepted")"));
    serve(compatible);
    runWorker(true, 4235);
    assert(statusContains(R"("check_failed":false)"));
    releaseService::mqttInstall(preDisconnectMqtt);
    assert(statusContains(R"("phase":"idle")") && !releaseService::lanInstall(preDisconnect));
    poll(true, 4325);
    assert(!task); // Reaching the request budget alone does not trigger an early periodic check.

    releaseService::mqttInstall(releaseService::mqttStatus().ticket);
    assert(statusContains(R"("request_id":null)"));
    poll();
    result = ota::Result::Installed;
    runWorker();
    assert(releaseService::directRestartAllowed());
    assert(downloads == 2 && statusContains(R"("phase":"restarting")") && statusContains(R"("update_percentage":100)"));
    assert(statusContains(R"("installed_version":"v1.0.0")") && statusContains(R"("ticket":null)"));
    assert(statusContains(R"("install_result":10)") && haContains(R"("install_result":0)"));
    assert(haContains(R"("boot_outcome":"pending")") && haContains(R"("boot_target":"v1.1.0")"));
    assert(testBlobs.at("OTA_ATTEMPT").substr(0, 7) == "\x02v1.1.0");
    assert(bootId() == initialBoot);
}
