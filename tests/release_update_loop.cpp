#include "network/ReleaseService.h"
#include "ble/FirmwareUpdate.h"
#include "ble/Telemetry.h"
#include <Arduino.h>
#include <esp_heap_caps.h>
#include <esp_http_client.h>
#include <freertos/task.h>

#include <algorithm>
#include <cassert>
#include <cstring>
#include <deque>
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
};
std::deque<Reply> replies;
size_t offset;
FakeTask task;
void *argument;
unsigned downloads;
bool failTask;
bool progressLocked;
bool busyWhenAssetCloses;
bool reconnectWhenPageCloses;
ota::Result result = ota::Result::Timeout;
ota::Progress progress{};
constexpr auto root = "https://github.com/niklasarnitz/brewpilot/releases/download/fw-v1.1.0/";
constexpr auto api = "https://api.github.com/repos/niklasarnitz/brewpilot/releases?per_page=4&page=";
const std::string image = std::string("BrewPilot-") + telemetry::machine + "-pcb-0.3-fw-v1.1.0.bin";
const std::string longUrl = "https://release-assets.githubusercontent.com/a?x=" + std::string(1100, 's');
constexpr std::string_view wrongUrl = "https://release-assets.githubusercontent.com.example/firmware";

void testGitHubFailures()
{
    using namespace firmware_releases;
    const auto trust = esp_crt_bundle_attach;
    const auto first = std::string(api) + "1";
    auto scan = [&] {
        Selector selector("v1.0.0", telemetry::machine, "0.3");
        unsigned requests;
        const bool complete = scanGitHub(selector, trust, requests, [] { return true; });
        assert(replies.empty() && !selector.latest());
        return complete;
    };
    fake::httpInitFails = true;
    assert(!scan());
    fake::httpInitFails = false;
    for (auto *error : {&fake::httpHeaderResult, &fake::httpOpenResult})
    {
        *error = -1;
        replies.push_back({first, 200, 0, {}, {}});
        assert(!scan());
        *error = ESP_OK;
    }
    for (const auto &reply : {Reply{first, 403, 0, {}, {}}, Reply{first, 200, -1, {}, {}},
                              Reply{first, 200, 32769, {}, {}}, Reply{first, 200, 0, std::string(32769, 'x'), {}}})
    {
        replies.push_back(reply);
        assert(!scan());
    }
    auto read = fake::httpRead;
    fake::httpRead = [](char *, int) { return -1; };
    replies.push_back({first, 200, 2, "[]", {}});
    assert(!scan());
    fake::httpRead = [&](char *out, int count) {
        fake::now += 15001;
        return read(out, count);
    };
    replies.push_back({first, 200, 2, "[]", {}});
    assert(!scan());
    fake::httpRead = std::move(read);
    fake::httpComplete = [] { return false; };
    replies.push_back({first, 200, 2, "[]", {}});
    assert(!scan());
    fake::httpComplete = [] { return true; };

    const auto malformed = R"([{"draft":true},{"draft":false,"prerelease":true},)"
                           R"({"draft":false,"prerelease":false,"assets":null},)"
                           R"({"tag_name":"fw-v2.0.0","draft":false,"prerelease":false,"assets":[)"
                           R"({"size":"64"},{"size":0},{"size":4294967296},{"size":3.2},{"size":64,"state":"new"}]},)"
                           R"({"draft":false,"prerelease":false,"assets":[]}])";
    // An overfull response isn't accepted as a terminal page. No candidate is usable.
    replies.push_back({first, 200, 0, malformed, {}});
    replies.push_back({std::string(api) + "2", 200, 0, "[]", {}});
    assert(scan());
    for (unsigned count : {31u, 32u, 33u})
    {
        for (unsigned i = 1; i <= count / 4; ++i)
            replies.push_back({std::string(api) + std::to_string(i), 200, 0, "[null,null,null,null]", {}});
        replies.push_back({std::string(api) + std::to_string(count / 4 + 1), 200, 0, count % 4 == 3 ? "[null,null,null]" :
                                                                                     count % 4 == 1 ? "[null]" : "[]", {}});
        assert(scan());
    }
    replies.push_back({first, 200, 32768, "[]" + std::string(32766, ' '), {}});
    assert(scan());
    for (unsigned i = 1; i <= 40; ++i)
        replies.push_back({std::string(api) + std::to_string(i), 200, 0, "[null,null,null,null]", {}});
    assert(!scan());
    read = fake::httpRead;
    fake::httpRead = [&](char *out, int count) {
        const auto bytes = read(out, count);
        if (bytes > 0)
            fake::now += 10001;
        return bytes;
    };
    for (unsigned i = 1; i <= 3; ++i)
        replies.push_back({std::string(api) + std::to_string(i), 200, 0, "[null,null,null,null]", {}});
    assert(!scan()); // Several slow pages exhaust the scan budget, before opening a fourth connection.
    fake::httpRead = std::move(read);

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
    std::exchange(task, nullptr)(argument);
    assert(replies.empty());
    poll(online, now);
}

void page(unsigned number, std::string body)
{
    replies.push_back({std::string(api) + std::to_string(number), 200, 0, std::move(body), {}});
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

unsigned long bootId()
{
    const auto status = releaseService::lanStatus();
    constexpr std::string_view marker = R"("boot_id":)";
    const auto start = status.find(marker);
    assert(start != std::string::npos);
    return std::stoul(status.substr(start + marker.size()));
}
} // namespace

int xTaskCreatePinnedToCore(FakeTask launch, const char *, int stack, void *data, int, void *, int)
{
    assert(!task && stack >= 8192);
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

int main(int argc, char **)
{
    if (argc > 1)
    {
        assert(statusContains(R"("request_id":null)"));
        assert(statusContains(R"("boot_confirmed":false)") && bootId() <= UINT32_MAX);
        assert(statusContains(R"("installed_version":")" BREWPILOT_FIRMWARE_VERSION "\""));
        assert(statusContains(R"("update_percentage":null)"));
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
        if (reconnectWhenPageCloses)
        {
            poll(false, 271);
            poll(true, 271);
        }
        replies.pop_front();
    };
    testGitHubFailures();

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
    // Ignore a PCB entry and an Android-only newer release; select the signed pair on page 2.
    page(1, R"([{"tag_name":"v0.3","draft":false,"prerelease":false,"assets":[]},{"tag_name":"fw-v9.0.0","draft":false,"prerelease":false,"assets":[{"name":"app.apk","size":1024,"state":"uploaded"}]},null,null])");
    const auto compatible = R"([{"tag_name":"fw-v1.1.0","draft":false,"prerelease":false,"body":"Release notes","assets":[{"name":")" + image +
                            R"(","size":1024,"state":"uploaded"},{"name":")" + image + R"(.sig","size":64,"state":"uploaded"}]}])";
    page(2, compatible);
    runWorker();
    assert(statusContains(R"("latest_version":"v1.1.0")") && statusContains(R"("ready":true)"));
    releaseService::setMachineReady(true, true); // Stable samples from the machine loop do not change the epoch.
    const auto busy = ticket();
    releaseService::setMachineReady(false, true);
    assert(!releaseService::lanInstall(busy));
    releaseService::setMachineReady(true, true);
    const auto previous = ticket();
    assert(previous == ticket());
    fake::now += 60000;
    const auto fresh = ticket();
    assert(previous != fresh && !releaseService::lanInstall(previous));
    const auto oldMqtt = releaseService::mqttStatus().ticket;
    assert(oldMqtt != fresh && oldMqtt == releaseService::mqttStatus().ticket);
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
    poll();
    prepare(true);
    runWorker();
    assert(!downloads && statusContains(R"("install_result":5)"));
    const auto rejected = ticket();
    releaseService::setMachineReady(false, true);
    assert(!releaseService::lanInstall(rejected) && statusContains(R"("install_result":5)"));
    releaseService::setMachineReady(true, true);
    const auto lowHeap = ticket();
    fake::freeHeap = 48 * 1024;
    assert(!releaseService::lanInstall(lowHeap) && statusContains(R"("install_result":5)"));
    fake::freeHeap = 100 * 1024;

    releaseService::mqttCommand("firmware_install", releaseService::mqttStatus().ticket);
    poll();
    releaseService::resetMqtt();
    runWorker();
    assert(!downloads && statusContains(R"("install_result":1)"));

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
    runWorker();
    assert(downloads == 1 && statusContains(R"("install_result":4)") && statusContains(R"("update_percentage":null)"));
    const auto lastLanTicket = ticket();
    assert(releaseService::lanInstall(lastLanTicket));
    failTask = true;
    poll();
    poll();
    assert(!task && downloads == 1 && statusContains(R"("install_result":6)"));
    failTask = false;

    const auto preDisconnect = ticket();
    const auto preDisconnectMqtt = releaseService::mqttStatus().ticket;
    assert(releaseService::lanInstall(preDisconnect));
    poll();
    poll(false);
    assert(!releaseService::lanInstall(preDisconnect) && releaseService::mqttStatus().ticket.empty());
    runWorker(false);
    assert(downloads == 1 && statusContains(R"("install_result":1)"));
    poll(true, 180);
    assert(!task);
    poll(true, 181);
    fake::freeHeap = 48 * 1024;
    runWorker(true, 181);
    fake::freeHeap = 100 * 1024;
    assert(statusContains(R"("check_failed":true)"));
    poll(true, 270);
    assert(!task);
    poll(true, 271);
    page(1, compatible);
    reconnectWhenPageCloses = true;
    runWorker(true, 271);
    reconnectWhenPageCloses = false;
    assert(statusContains(R"("check_failed":true)") && statusContains(R"("ticket":null)"));
    releaseService::mqttCommand("firmware_check", "check");
    poll(true, 360);
    assert(!task);
    poll(true, 361);
    page(1, "not JSON");
    runWorker(true, 361);
    poll(true, 451);
    releaseService::setMachineReady(false, true);
    runWorker(true, 451);
    releaseService::setMachineReady(true, true);
    assert(statusContains(R"("check_failed":true)"));
    poll(true, 541);
    page(1, compatible);
    runWorker(true, 541);
    assert(!task);
    releaseService::mqttCommand("firmware_check", "check");
    poll(true, 630);
    assert(!task);
    poll(true, 631);
    page(1, compatible);
    runWorker(true, 631);
    assert(statusContains(R"("check_failed":false)"));
    releaseService::mqttCommand("firmware_install", preDisconnectMqtt);
    assert(statusContains(R"("phase":"idle")") && !releaseService::lanInstall(preDisconnect));
    poll(true, 721);
    assert(!task); // Reaching the request budget alone does not trigger an early periodic check.

    releaseService::mqttCommand("firmware_install", releaseService::mqttStatus().ticket);
    assert(statusContains(R"("request_id":null)"));
    poll();
    prepare();
    result = ota::Result::Installed;
    runWorker();
    assert(downloads == 2 && statusContains(R"("phase":"restarting")") && statusContains(R"("update_percentage":100)"));
    assert(statusContains(R"("installed_version":"v1.0.0")") && statusContains(R"("ticket":null)"));
    assert(bootId() == initialBoot);
}
