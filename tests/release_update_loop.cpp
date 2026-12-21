#include "network/ReleaseService.h"
#include "ble/FirmwareUpdate.h"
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
#include <fstream>
#include <thread>
#include <utility>

namespace
{
struct Reply
{
    std::string url;
    int status;
    int64_t length;
    std::string body;
    std::string location;
    std::string link{};
};
std::deque<Reply> replies;
size_t offset;
FakeTask task;
void *argument;
unsigned downloads;
bool failTask;
bool progressLocked;
bool busyWhenAssetCloses;
bool samplingWhenAssetCloses;
bool busyBeforePreparationWrite;
bool reconnectWhenPageCloses;
bool brokerRestartWhenAssetCloses;
ota::Result result = ota::Result::Timeout;
ota::Progress progress{};
constexpr auto root = "https://github.com/niklasarnitz/brewpilot/releases/download/fw-v1.1.0/";
constexpr auto api = "https://api.github.com/repos/niklasarnitz/brewpilot/releases?per_page=1&page=";
constexpr auto nextLink = R"(<https://api.github.com/repositories/885340920/releases?per_page=1&page=2>; rel="next", <https://api.github.com/repositories/885340920/releases?per_page=1&page=6>; rel="last")";
const std::string image = std::string("BrewPilot-") + build::machine + "-pcb-0.3-fw-v1.1.0.bin";
const std::string longUrl = "https://release-assets.githubusercontent.com/a?x=" + std::string(1100, 's');
constexpr std::string_view wrongUrl = "https://release-assets.githubusercontent.com.example/firmware";

void testGitHub(const char *fixture)
{
    using namespace firmware_releases;
    const auto trust = esp_crt_bundle_attach;
    const auto first = std::string(api) + "1";
    const auto second = std::string(api) + "2";
    auto scan = [&] {
        Selector selector("v1.0.0", build::machine, "0.3");
        unsigned requests, nextPage = 1;
        const auto complete = scanGitHub(selector, nextPage, trust, requests, [] { return ScanResult::Complete; });
        assert(replies.empty() && !selector.latest());
        return complete;
    };
    fake::httpInitFails = true;
    assert(scan() == ScanResult::Transport);
    fake::httpInitFails = false;
    for (auto *error : {&fake::httpHeaderResult, &fake::httpOpenResult})
    {
        *error = -1;
        replies.push_back({first, 200, 0, {}, {}});
        assert(scan() == ScanResult::Transport);
        *error = ESP_OK;
    }
    for (const auto &reply : {Reply{first, 403, 0, {}, {}}, Reply{first, 200, -1, {}, {}},
                              Reply{first, 200, 3, "[]", {}}})
    {
        replies.push_back(reply);
        assert(scan() == ScanResult::Transport);
    }
    constexpr size_t limit = 24 * 1024;
    for (const auto &reply : {Reply{first, 200, limit + 1, {}, {}}, Reply{first, 200, 0, std::string(limit + 1, 'x'), {}},
                              Reply{first, 200, 0, "[]", {}, std::string(4097, 'x')}})
    {
        replies.push_back(reply);
        assert(scan() == ScanResult::Format);
    }
    auto read = fake::httpRead;
    fake::httpRead = [](char *, int) { return -1; };
    replies.push_back({first, 200, 2, "[]", {}});
    assert(scan() == ScanResult::Transport);
    fake::httpRead = [&](char *out, int count) {
        fake::now += 15001;
        return read(out, count);
    };
    replies.push_back({first, 200, 2, "[]", {}});
    assert(scan() == ScanResult::Transport);
    fake::httpRead = std::move(read);
    fake::httpComplete = [] { return false; };
    replies.push_back({first, 200, 0, "[]", {}});
    assert(scan() == ScanResult::Transport);
    fake::httpComplete = [] { return true; };

    for (const char *candidate : {R"([{"draft":true}])", R"([{"draft":false,"prerelease":true}])",
                                  R"([{"draft":false,"prerelease":false,"assets":null}])",
                                  R"([{"tag_name":"fw-v2.0.0","draft":false,"prerelease":false,"assets":[)"
                                  R"({"size":"64"},{"size":0},{"size":4294967296},{"size":3.2},{"size":64,"state":"new"}]}])"})
    {
        replies.push_back({first, 200, 0, candidate, {}});
        assert(scan() == ScanResult::Complete);
    }
    std::string dense = "[0";
    for (unsigned i = 0; i < 384; ++i)
        dense.append(",0");
    dense += ']';
    std::string containers = "[[]";
    for (unsigned i = 0; i < 193; ++i)
        containers.append(",[]");
    containers += ']';
    for (const auto &invalid : {dense, containers, std::string(25, '['), std::string("]"),
                                std::string("[]\0[]", 5), std::string("[null,null]"), std::string("not JSON")})
    {
        replies.push_back({first, 200, 0, invalid, {}});
        assert(scan() == ScanResult::Format);
    }
    replies.push_back({first, 200, limit, "[]" + std::string(limit - 2, ' '), {}});
    assert(scan() == ScanResult::Complete);
    for (const bool hasMore : {false, true})
    {
        for (unsigned i = 1; i <= 40; ++i)
            replies.push_back({std::string(api) + std::to_string(i), 200, 0, "[null]", {}, i < 40 || hasMore ? nextLink : ""});
        assert(scan() == (hasMore ? ScanResult::Incomplete : ScanResult::Complete));
    }
    read = fake::httpRead;
    fake::httpRead = [&](char *out, int count) {
        const auto bytes = read(out, count);
        if (bytes > 0)
            fake::now += 10001;
        return bytes;
    };
    for (unsigned i = 1; i <= 3; ++i)
        replies.push_back({std::string(api) + std::to_string(i), 200, 0, "[null]", {}, nextLink});
    assert(scan() == ScanResult::Incomplete);
    fake::httpRead = std::move(read);

    // Captured GitHub page, replayed both as fixed-length and as decoded chunked data (IDF returns 0).
    std::ifstream file(fixture, std::ios::binary);
    const std::string captured((std::istreambuf_iterator<char>(file)), {});
    assert(captured.size() > 13'000);
    for (const int64_t length : {int64_t(captured.size()), int64_t(0)})
    {
        Selector selector("v0.1.3", build::machine, "0.3");
        unsigned requests = 0, nextPage = 1;
        replies.push_back({first, 200, length, captured, {}, nextLink});
        replies.push_back({second, 200, 0, "[null]", {}, R"(<https://api.github.com/repositories/885340920/releases?per_page=1&page=1>; rel="prev")"});
        assert(scanGitHub(selector, nextPage, trust, requests, [] { return ScanResult::Complete; }) == ScanResult::Complete);
        assert(replies.empty() && requests == 2 && selector.latest() && selector.latest()->tag == "fw-v0.1.4");
    }

    const auto asset = std::string(root) + image;
    const auto sig = asset + ".sig";
    const Update update{"fw-v1.1.0", {}, image, image + ".sig", 1024};
    auto resolve = [&] {
        auto download = prepareGitHubDownload(update, trust);
        assert(replies.empty());
        return download;
    };
    auto signature = [&] { replies.push_back({sig, 200, 64, std::string(64, 's'), {}}); };
    replies.push_back({sig, 200, 64, std::string(63, 's'), {}});
    assert(!resolve());
    fake::httpComplete = [] { return false; };
    signature();
    assert(!resolve());
    fake::httpComplete = [] { return true; };
    fake::httpInitFails = true;
    assert(!resolve());
    fake::httpInitFails = false;
    for (const auto &reply : {Reply{asset, 404, 0, {}, {}}, Reply{asset, 302, -1, {}, longUrl},
                              Reply{asset, 200, 1023, {}, {}}, Reply{asset, 302, 0, {}, std::string(4097, 'x')}})
    {
        signature();
        replies.push_back(reply);
        assert(!resolve());
    }
    constexpr auto storage = "https://objects.githubusercontent.com/";
    for (const std::string &suffix : {std::string{}, std::string("a b"), std::string("a\x7f"),
                                      std::string("a\\b"), std::string("a#b")})
    {
        signature();
        replies.push_back({asset, 307, 0, {}, storage + suffix});
        assert(!resolve());
    }
    replies.push_back({sig, 307, 0, {}, longUrl});
    replies.push_back({longUrl, 302, 0, {}, std::string(storage) + "again"});
    assert(!resolve());
    replies.push_back({sig, 307, 0, {}, longUrl});
    replies.push_back({longUrl, 200, 64, std::string(64, 's'), {}});
    replies.push_back({asset, 200, 1024, {}, {}});
    assert(resolve()->url == asset);
    signature();
    replies.push_back({asset, 307, 0, {}, std::string(storage) + "firmware"});
    assert(resolve()->url == std::string(storage) + "firmware");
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
        if (samplingWhenAssetCloses && passes == 1)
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

void page(unsigned number, std::string body, bool next = false)
{
    replies.push_back({std::string(api) + std::to_string(number), 200, 0, std::move(body), {}, next ? nextLink : ""});
}

void prepare(bool unsafe = false)
{
    replies.push_back({root + image + ".sig", 200, 64, std::string(64, '\x5a'), {}});
    replies.push_back({root + image, 302, 0, {}, unsafe ? std::string(wrongUrl) : longUrl});
}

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
                                     const std::array<uint8_t, ota::Verifier::signatureSize> &signature)
{
    assert(!task && url == longUrl && size == 1024);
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
    const bool pagination = scenario == "pagination";
    if (argc > 1 && !pagination && scenario != "lan-check")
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
        assert(config.url == reply.url && size_t(config.buffer_size_tx) > reply.url.size());
        fake::httpLength = reply.length;
        fake::httpStatus = reply.status;
        esp_http_client_event_t other{0, nullptr, nullptr, config.user_data};
        config.event_handler(&other);
        other = {HTTP_EVENT_ON_HEADER, "Content-Length", "0", config.user_data};
        config.event_handler(&other);
        esp_http_client_event_t event{HTTP_EVENT_ON_HEADER, "location", reply.location.c_str(), config.user_data};
        config.event_handler(&event);
        if (!reply.link.empty())
        {
            event = {HTTP_EVENT_ON_HEADER, "link", reply.link.c_str(), config.user_data};
            config.event_handler(&event);
        }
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
        if (busyWhenAssetCloses && replies.front().location == longUrl)
            releaseService::setMachineReady(false, true);
        if (samplingWhenAssetCloses && replies.front().location == longUrl)
            releaseService::setMachineReady(true, true, true);
        if (brokerRestartWhenAssetCloses && replies.front().location == longUrl)
            releaseService::resetMqtt();
        if (reconnectWhenPageCloses)
        {
            poll(false, 391);
            poll(true, 391);
        }
        replies.pop_front();
    };
    const auto compatible = R"([{"tag_name":"fw-v1.1.0","draft":false,"prerelease":false,"body":"Release notes","assets":[{"name":")" + image +
                            R"(","size":1024,"state":"uploaded"},{"name":")" + image + R"(.sig","size":64,"state":"uploaded"}]}])";

    if (scenario == "lan-check")
    {
        releaseService::setMachineReady(true, true);
        poll();
        page(1, compatible);
        runWorker();
        releaseService::mqttCommand("firmware_install", "stale-ticket");
        const auto haUnchanged = [] { assert(haContains(R"("command_status":"stale")")); };

        poll(true, 90);
        releaseService::lanCheck(); // Rejected while still on cooldown; never queued.
        haUnchanged();
        poll(true, 91);
        assert(!task);

        releaseService::mqttCommand("firmware_check", "check");
        releaseService::resetMqtt();
        poll(true, 92);
        assert(!task); // The same broker reset still cancels an MQTT-only request.

        releaseService::mqttCommand("firmware_check", "check");
        releaseService::lanCheck();
        releaseService::resetMqtt();
        haUnchanged(); // A status read can observe the reset before the network poll.
        poll(true, 93);
        assert(task && statusContains(R"("phase":"checking")"));
        haUnchanged();
        releaseService::lanCheck(); // A rejected LAN request must not report HA busy.
        haUnchanged();
        page(1, "[]");
        runWorker(true, 93);
        assert(statusContains(R"("latest_version":"v1.0.0")") && !statusContains("command_status"));
        poll(true, 183);
        assert(!task);
        return 0;
    }

    if (pagination)
    {
        const std::string_view last = argv[2];
        auto newer = compatible;
        for (size_t at = newer.find("1.1.0"); at != std::string::npos; at = newer.find("1.1.0", at + 5))
            newer.replace(at, 5, "1.2.0");

        releaseService::setMachineReady(true, true);
        poll();
        if (last == "late")
        {
            page(1, compatible);
            runWorker(true, 21601);
            assert(haContains(R"("check_status":"limit")"));
            assert(statusContains(R"("latest_version":"v1.0.0")") && statusContains(R"("ticket":null)"));
            return 0;
        }
        const bool hasOffer = last == "install" || last == "age";
        uint64_t started = 1;
        if (hasOffer)
        {
            page(1, compatible);
            runWorker();
            assert(!ticket().empty() && !releaseService::mqttStatus().ticket.empty());
            poll(true, 91);
            releaseService::mqttCommand("firmware_check", "check");
            started = 92;
            poll(true, started);
            assert(statusContains(R"("ticket":null)") && releaseService::mqttStatus().ticket.empty());
        }
        const bool busy = last == "busy" || last == "heap";
        if (busy)
        {
            auto cleanup = fake::httpCleanup;
            fake::httpCleanup = [cleanup, last] {
                cleanup();
                if (last == "busy")
                    releaseService::setMachineReady(false, true);
                else
                    fake::freeHeap = 48 * 1024;
            };
            page(1, compatible, true);
            runWorker();
            fake::httpCleanup = std::move(cleanup);
            assert(haContains(R"("check_status":"incomplete")") && statusContains(R"("check_failed":false)"));
            poll(true, 91);
            assert(!task);
            releaseService::setMachineReady(true, true);
            fake::freeHeap = 100 * 1024;
            poll(true, 92);
            page(2, "[null]");
            runWorker(true, 92);
            assert(statusContains(R"("latest_version":"v1.1.0")") && !ticket().empty());
            return 0;
        }
        const unsigned batch = last == "timed" ? 3 : 40;
        if (last == "timed")
        {
            auto read = fake::httpRead;
            fake::httpRead = [read](char *out, int count) {
                const int bytes = read(out, count);
                if (bytes > 0)
                    fake::now += 10001;
                return bytes;
            };
        }
        for (unsigned i = 1; i <= batch; ++i)
            page(i, i == 1 ? (hasOffer ? newer : compatible) : "[null]", i < batch || last != "terminal");
        runWorker(true, started);
        if (last == "terminal")
        {
            assert(statusContains(R"("latest_version":"v1.1.0")") && !ticket().empty());
            poll(false, 2);
            assert(statusContains(R"("ticket":null)"));
            return 0;
        }
        assert(haContains(R"("check_status":"incomplete")") && statusContains(R"("phase":"idle")"));
        if (hasOffer)
        {
            assert(statusContains(R"("latest_version":"v1.1.0")") && !ticket().empty() && !releaseService::mqttStatus().ticket.empty());
            if (last == "install")
            {
                assert(releaseService::lanInstall(ticket()));
                poll(true, started + 1);
                prepare(true); // Only the v1.1.0 asset URLs are accepted by the fake.
                runWorker(true, started + 1);
                assert(statusContains(R"("install_result":5)"));
                poll(true, started + 3600);
                assert(!task);
                releaseService::mqttCommand("firmware_check", "check");
                poll(true, started + 3601);
                page(1, "[]");
                runWorker(true, started + 3601);
            }
            else
            {
                const auto offered = ticket();
                releaseService::setMachineReady(false, true);
                poll(true, started + 21600);
                assert(haContains(R"("check_status":"limit")") && statusContains(R"("check_failed":true)"));
                releaseService::setMachineReady(true, true);
                assert(!releaseService::lanInstall(offered) && releaseService::mqttStatus().ticket.empty());
                poll(true, started + 22499);
                assert(!task);
                poll(true, started + 22500);
                page(1, "[]");
                runWorker(true, started + 22500);
            }
            assert(statusContains(R"("latest_version":"v1.0.0")") && statusContains(R"("ticket":null)"));
            return 0;
        }
        assert(statusContains(R"("latest_version":"v1.0.0")") && statusContains(R"("ticket":null)") && releaseService::mqttStatus().ticket.empty());
        if (last == "limit")
        {
            for (unsigned first = 41; first <= 121; first += 40)
            {
                started += 3600;
                poll(true, started);
                for (unsigned i = first; i < first + 40; ++i)
                    page(i, "[null]", true);
                runWorker(true, started);
            }
            assert(haContains(R"("check_status":"limit")") && statusContains(R"("check_failed":true)"));
            assert(statusContains(R"("ticket":null)") && releaseService::mqttStatus().ticket.empty());
            poll(true, started + 3599);
            assert(!task);
            poll(true, started + 3600);
            page(1, "[]");
            runWorker(true, started + 3600);
            return 0;
        }
        releaseService::mqttCommand("firmware_check", "check");
        assert(haContains(R"("command_status":"busy")"));
        const unsigned cooldown = batch * 90;
        poll(true, cooldown);
        assert(!task);
        if (last == "disconnect")
        {
            poll(false, 3600);
            assert(haContains(R"("check_status":"transport")"));
            poll(true, 3720);
            page(1, "[]"); // Reconnect starts a new scan and cannot publish the old partial candidate.
            runWorker(true, 3720);
            assert(statusContains(R"("latest_version":"v1.0.0")") && statusContains(R"("ticket":null)"));
            return 0;
        }
        releaseService::setMachineReady(false, true);
        poll(true, cooldown + 1);
        assert(!task);
        releaseService::setMachineReady(true, true);
        poll(true, cooldown + 2);
        page(batch + 1, last == "better" ? newer : last == "invalid" ? "not JSON" : "[null]");
        runWorker(true, cooldown + 2);
        if (last == "invalid")
        {
            assert(haContains(R"("check_status":"format")") && statusContains(R"("check_failed":true)"));
            assert(statusContains(R"("latest_version":"v1.0.0")") && statusContains(R"("ticket":null)") && releaseService::mqttStatus().ticket.empty());
        }
        else
        {
            assert(haContains(R"("check_status":"complete")") && !ticket().empty() && !releaseService::mqttStatus().ticket.empty());
            assert(statusContains(last == "better" ? R"("latest_version":"v1.2.0")" : R"("latest_version":"v1.1.0")"));
        }
        return 0;
    }
    testGitHub(BREWPILOT_RELEASE_FIXTURE);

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
    releaseService::mqttCommand("firmware_check", "check");
    assert(haContains(R"("command_status":"busy")"));
    // Ignore a PCB entry and an Android-only newer release; select the signed pair on page 3.
    page(1, R"([{"tag_name":"v0.3","draft":false,"prerelease":false,"assets":[]}])", true);
    page(2, R"([{"tag_name":"fw-v9.0.0","draft":false,"prerelease":false,"assets":[{"name":"app.apk","size":1024,"state":"uploaded"}]}])", true);
    page(3, compatible);
    runWorker();
    assert(statusContains(R"("latest_version":"v1.1.0")") && statusContains(R"("ready":true)"));
    releaseService::mqttCommand("firmware_check", "wrong-payload");
    assert(haContains(R"("command_status":"busy")"));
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
    releaseService::mqttCommand("firmware_install", oldMqtt);
    assert(!task && statusContains(R"("request_id":null)"));

    // Concurrent brokers and clients share one slot, regardless of who wins the mutex.
    const auto ha = releaseService::mqttStatus().ticket;
    bool admitted = false;
    std::thread mqtt([&] { releaseService::mqttCommand("firmware_install", ha); });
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
    releaseService::mqttCommand("firmware_check", "check");
    assert(haContains(R"("command_status":"busy")"));
    poll();
    prepare(true);
    runWorker();
    assert(!downloads && statusContains(R"("install_result":5)"));
    const auto rejected = ticket();
    releaseService::setMachineReady(false, true);
    assert(!releaseService::lanInstall(rejected) && statusContains(R"("install_result":5)"));
    const auto busyMqtt = releaseService::mqttStatus().ticket;
    releaseService::mqttCommand("firmware_install", busyMqtt);
    assert(haContains(R"("command_status":"busy")") && haContains(R"("install_result":5)"));
    releaseService::setMachineReady(true, true);
    releaseService::mqttCommand("firmware_install", busyMqtt);
    assert(haContains(R"("command_status":"stale")") && !task);
    const auto lowHeap = ticket();
    fake::freeHeap = 48 * 1024;
    assert(!releaseService::lanInstall(lowHeap) && statusContains(R"("install_result":5)"));
    fake::freeHeap = 100 * 1024;

    releaseService::mqttCommand("firmware_install", releaseService::mqttStatus().ticket);
    poll();
    releaseService::resetMqtt();
    runWorker();
    assert(!downloads && statusContains(R"("install_result":5)"));

    releaseService::mqttCommand("firmware_install", releaseService::mqttStatus().ticket);
    poll();
    prepare();
    brokerRestartWhenAssetCloses = true;
    runWorker();
    brokerRestartWhenAssetCloses = false;
    assert(!downloads && statusContains(R"("install_result":5)"));

    assert(releaseService::lanInstall(ticket()));
    poll();
    fake::freeHeap = 48 * 1024;
    runWorker();
    fake::freeHeap = 100 * 1024;
    assert(!downloads && statusContains(R"("install_result":1)"));

    assert(releaseService::lanInstall(ticket()));
    poll();
    prepare();
    busyWhenAssetCloses = true;
    runWorker();
    busyWhenAssetCloses = false;
    assert(!downloads && statusContains(R"("install_result":1)"));
    releaseService::setMachineReady(true, true);

    assert(releaseService::lanInstall(ticket()));
    poll();
    prepare();
    busyBeforePreparationWrite = true;
    runWorker();
    busyBeforePreparationWrite = false;
    assert(!downloads && !testBlobs.count("OTA_ATTEMPT") && statusContains(R"("install_result":1)"));
    releaseService::setMachineReady(true, true);

    for (const bool namespaceUnavailable : {false, true})
    {
        assert(releaseService::lanInstall(ticket()));
        poll();
        prepare();
        testFailOpen = namespaceUnavailable;
        testFailWriteKey = namespaceUnavailable ? "" : "OTA_ATTEMPT";
        runWorker();
        testFailOpen = false;
        testFailWriteKey.clear();
        assert(!downloads && statusContains(R"("install_result":7)"));
    }

    assert(releaseService::lanInstall(ticket()));
    poll();
    prepare();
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
    prepare();
    samplingWhenAssetCloses = true;
    runWorker();
    samplingWhenAssetCloses = false;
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
    poll(true, 270);
    assert(!task);
    poll(true, 271);
    replies.push_back({std::string(api) + "1", 403, 0, {}, {}});
    runWorker(true, 271);
    assert(statusContains(R"("check_failed":true)") && haContains(R"("check_status":"transport")"));
    poll(true, 390);
    assert(!task);
    poll(true, 391);
    page(1, compatible, true);
    reconnectWhenPageCloses = true;
    runWorker(true, 391);
    reconnectWhenPageCloses = false;
    assert(statusContains(R"("check_failed":true)") && statusContains(R"("ticket":null)"));
    releaseService::mqttCommand("firmware_check", "check");
    assert(haContains(R"("command_status":"rate_limited")"));
    poll(true, 630);
    assert(!task);
    poll(true, 631);
    page(1, "not JSON");
    runWorker(true, 631);
    assert(haContains(R"("check_status":"format")") && statusContains(R"("latest_version":"v1.1.0")"));
    poll(true, 4230);
    assert(!task);
    poll(true, 4231);
    page(1, compatible);
    runWorker(true, 4231);
    assert(!task);
    poll(true, 4321);
    releaseService::setMachineReady(false, true);
    releaseService::mqttCommand("firmware_check", "check");
    assert(haContains(R"("command_status":"busy")"));
    releaseService::setMachineReady(true, true);
    poll(true, 4322);
    assert(!task);
    releaseService::mqttCommand("firmware_check", "check");
    releaseService::setMachineReady(false, true);
    poll(true, 4323);
    releaseService::setMachineReady(true, true);
    poll(true, 4324);
    assert(!task);
    releaseService::mqttCommand("firmware_check", "check");
    poll(true, 4325);
    assert(haContains(R"("command_status":"accepted")"));
    page(1, compatible);
    runWorker(true, 4325);
    assert(statusContains(R"("check_failed":false)"));
    releaseService::mqttCommand("firmware_install", preDisconnectMqtt);
    assert(statusContains(R"("phase":"idle")") && !releaseService::lanInstall(preDisconnect));
    poll(true, 4415);
    assert(!task); // Reaching the request budget alone does not trigger an early periodic check.

    releaseService::mqttCommand("firmware_install", releaseService::mqttStatus().ticket);
    assert(statusContains(R"("request_id":null)"));
    poll();
    prepare();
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
