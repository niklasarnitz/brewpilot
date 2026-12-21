#include "ble/Ble.h"
#include "Log.h"
#include "NimBLEDevice.h"
#include "config/SelectedMachine.h"
#include "esp_mac.h"
#include "network/Network.h"

#include <cstdarg>
#include <cstdlib>

namespace
{
constexpr auto serviceId = "6E400001-B5A3-F393-E0A9-E50E24DCCA9E";
#if defined(BREWPILOT_MACHINE_RANCILIO_S27)
constexpr auto name = "BrewPilot-S27-12A004BC00FE";
constexpr auto machineId = "rancilio-s27";
constexpr uint8_t model = 1;
#else
constexpr auto name = "BrewPilot-M29-12A004BC00FE";
constexpr auto machineId = "la-cimbali-m29-select";
constexpr uint8_t model = 2;
#endif

std::vector<std::string> logs;
std::vector<std::string> started;
std::vector<uint16_t> otaDisconnects;
unsigned networkDisconnects = 0;
std::vector<uint64_t> updatePolls;

NimBLECharacteristic &characteristic(const char *uuid)
{
    for (const auto &candidate : NimBLEDevice::server.service.characteristics)
        if (candidate->uuid == std::string(uuid) + "-B5A3-F393-E0A9-E50E24DCCA9E")
            return *candidate;
    std::fprintf(stderr, "Missing characteristic %s\n", uuid);
    std::abort();
}

NimBLECharacteristic &tx() { return characteristic("6E400003"); }
NimBLECharacteristic &status() { return characteristic("6E400004"); }
NimBLECharacteristic &statusV2() { return characteristic("6E400012"); }
NimBLECharacteristic &backflushSetting() { return characteristic("6E400006"); }
NimBLECharacteristic &scaleSetting() { return characteristic("6E400007"); }
NimBLECharacteristic &doseSetting() { return characteristic("6E40000C"); }
NimBLECharacteristic &history() { return characteristic("6E40000D"); }
NimBLECharacteristic &activity() { return characteristic("6E40000E"); }

void runTask()
{
    assert(fake::task);
    try { fake::task(nullptr); }
    catch (const fake::StopTask &) { return; }
    assert(false && "BLE task returned instead of blocking or deleting itself");
}

void stop(uint64_t time)
{
    fake::at(time, [] { throw fake::StopTask{}; });
}

void resetBoot()
{
    assert(fake::events.empty());
    fake::now = 0;
    fake::queues.clear();
    fake::allocations = fake::failAllocation = fake::taskCreates = 0;
    fake::failMac = fake::failTask = fake::taskDeleted = false;
    fake::task = nullptr;
    NimBLEDevice::server = {};
    NimBLEDevice::advertising = {};
    logs.clear();
    started.clear();
}

void bootFailures()
{
    scale::Request scaleRequest;
    doses::Request doseRequest;
    Published snapshot;
    shots::Log log;
    for (unsigned allocation = 1; allocation <= 8; ++allocation)
    {
        resetBoot();
        fake::failAllocation = allocation;
        fake::failTask = allocation == 8;
        startBle();
        assert(fake::taskCreates == (allocation == 8) && !fake::task);
        assert(logs == std::vector<std::string>{"BLE unavailable; continuing with USB only"});
        assert(!latestSnapshot(snapshot) && !latestHistory(log));
        assert(!takeScaleRequest(scaleRequest) && !takeDoseRequest(doseRequest));
        protocol::Request request;
        assert(!takeProtocolRequest(request));
        publishSnapshot({});
        publishHistory({});
        assert(latestSnapshot(snapshot) == (allocation != 2));
        assert(latestHistory(log) == (allocation != 3));
    }

    resetBoot();
    fake::failMac = true;
    startBle();
    runTask();
    assert(fake::taskDeleted && NimBLEDevice::name.empty() && started.empty());
    assert(logs == std::vector<std::string>{"Factory MAC unavailable; continuing with USB only"});

    for (const bool failGatt : {false, true})
    {
        resetBoot();
        NimBLEDevice::server.failStart = failGatt;
        NimBLEDevice::advertising.fail = !failGatt;
        startBle();
        publishHistory({});
        publishSnapshot({});
        stop(1);
        runTask();
        assert(!NimBLEDevice::advertising.started);
        assert((NimBLEDevice::server.serviceChangedSize == 0) == failGatt);
        assert((started == std::vector<std::string>{"ota", "network", "scale"}));
        assert(logs == std::vector<std::string>{"Advertising failed"});
    }
}

void settings(NimBLEConnInfo &peer)
{
    using namespace NIMBLE_PROPERTY;
    for (const auto *setting : {&scaleSetting(), &doseSetting(), &backflushSetting()})
        assert((setting->properties & (WRITE | WRITE_ENC)) == (WRITE | WRITE_ENC));

    scale::Request scaleRequest;
    Bytes scaleWrite{2, 17, 3, 0x82, 0x11, 6, 7, 8, 9, 10, 11};
    scaleSetting().write(peer, {2});
    scaleSetting().write(peer, {2, 0, 3, 4, 5, 6, 7, 8, 9, 10, 11});
    assert(!takeScaleRequest(scaleRequest));
    scaleSetting().write(peer, scaleWrite);
    assert(takeScaleRequest(scaleRequest) && Bytes(scaleRequest.begin(), scaleRequest.end()) == scaleWrite);

    doses::Request doseRequest;
    doseSetting().write(peer, {2});
    doseSetting().write(peer, {2, 0, 4, 8});
    doseSetting().write(peer, {2, 19, 4});
    assert(!takeDoseRequest(doseRequest));
    for (const Bytes &write : {Bytes{2, 19, 4, 8}, Bytes{1, 7, 2, 3, 4, 5, 6, 7, 8, 9},
                               Bytes{3, 8, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17}})
    {
        doseSetting().write(peer, write);
        auto expected = write;
        expected.resize(18);
        assert(takeDoseRequest(doseRequest) && Bytes(doseRequest.begin(), doseRequest.end()) == expected);
    }

    assert((backflushSetting().value == Bytes{1, 0, 5, 0}));
    backflushSetting().write(peer, {1, 73, 9});
    const auto request = backflushMailbox.take();
    assert(request.pending && request.valid && request.id == 73 && request.count == 9);
    // Long reads can return the stored value without calling readEvent again.
    assert((backflushSetting().value == Bytes{1, 0, 5, 0}));
    backflushMailbox.publish({1, 73, 9, backflush::Result::Saved});
    assert((backflushSetting().read(peer) == Bytes{1, 73, 9, 0}));
}

void logLine(const std::string &text)
{
    LogLine line{};
    assert(text.size() <= sizeof(line.bytes));
    std::copy(text.begin(), text.end(), line.bytes);
    line.length = text.size();
    queueBleLog(line);
}

void readFaults(NimBLEConnInfo &peer, const Bytes &freshStatus)
{
    // Leave the previous page cached but move the cursor. Encoding from the old
    // log after a failed peek would now replace the cached page with a bare header.
    history().write(peer, {1, 5, 3, 2, 0x81});
    const auto unchanged = [&](auto attempt) {
        const std::array characteristics{&tx(), &status(), &scaleSetting(), &activity(), &doseSetting(), &history()};
        std::array<std::pair<Bytes, size_t>, characteristics.size()> before;
        for (size_t i = 0; i < characteristics.size(); ++i)
            before[i] = {characteristics[i]->value, characteristics[i]->notifications.size()};
        attempt();
        for (size_t i = 0; i < characteristics.size(); ++i)
        {
            assert(characteristics[i]->value == before[i].first);
            assert(characteristics[i]->notifications.size() == before[i].second);
        }
    };

    for (auto *c : {&status(), &history()})
        unchanged([c, &peer] {
            fake::failNextPeek = true;
            c->read(peer);
            assert(!fake::failNextPeek);
        });
    unchanged([&peer] {
        // Inject a misrouted backend callback below the GATT permissions check.
        assert(!(tx().properties & NIMBLE_PROPERTY::READ));
        tx().readEvent(peer);
    });

    assert(status().read(peer) == freshStatus);
    const auto page = history().read(peer);
    assert(page.size() == 38 && (Bytes(page.begin(), page.begin() + 12) ==
                                Bytes{1, 0x21, 0x43, 6, 3, 2, 0x81, 1, 6, 3, 2, 0x81}));
}

void checkInitialConnection(NimBLEConnInfo &peer, const Published &first)
{
    const auto &advert = NimBLEDevice::advertising;
    assert(advert.started && advert.scanResponse && advert.name == name && advert.uuid == serviceId);
    assert(NimBLEDevice::name == name && NimBLEDevice::server.readvertise);
    assert(NimBLEDevice::bonding && !NimBLEDevice::mitm && NimBLEDevice::secureConnections);
    assert((started == std::vector<std::string>{"ota", "network", "advertising", "scale"}));
    assert(logs == std::vector<std::string>{std::string("Advertising as ") + name});
    const auto &registered = NimBLEDevice::server.service.characteristics;
    const std::array expected{
        // Original prefix from a032469: telemetry/settings, then OTA, then network.
        "6E400003", "6E400004", "6E400005", "6E400006", "6E400007", "6E40000C", "6E40000D", "6E40000E",
        "6E400008", "6E400009", "6E40000A", "6E40000B",
        "6E400011", "6E400010", "6E40000F", "6E400012"};
    assert(registered.size() == expected.size());
    assert(NimBLEDevice::server.serviceChangedSize == registered.size());
    for (size_t i = 0; i < expected.size(); ++i)
        assert(registered[i].get() == &characteristic(expected[i]));
    NimBLEConnInfo guest{0x235, false};
    auto &publicInfo = characteristic("6E400005");
    const auto info = publicInfo.read(guest);
    assert(std::string(info.begin(), info.end()) == std::string(R"({"protocol":3,"machine":")") + machineId +
           R"(","pcb":")" BREWPILOT_PCB_REV R"(","firmware":")" BREWPILOT_FIRMWARE_VERSION
           R"(","id":"12A004BC00FE","networkModes":true})");
    NimBLEDevice::advertising.name = "Front counter";
    assert(publicInfo.read(guest) == info && status().read(guest).empty());
    assert(statusV2().read(guest).empty());
    NimBLEDevice::advertising.name = name;

    assert((status().read(peer) == Bytes{1, 0x5A, 2, 4, 0xA1, 3, 5, model,
                                         0x34, 0x12, 0xFF, 0xFF, 0x11, 0x47, 0x21, 0x82, 4, 3, 2, 1}));
    auto initialV2 = status().value;
    initialV2[0] = 2;
    assert(statusV2().read(peer) == initialV2);
    Bytes scaleStatus(first.scale.begin(), first.scale.end());
    assert(scaleSetting().read(peer) == scaleStatus);
    scaleStatus.insert(scaleStatus.end(), {2, 3});
    assert(activity().read(peer) == scaleStatus);
    assert(doseSetting().read(peer) == Bytes(first.doses.begin(), first.doses.begin() + 17));
    settings(peer);
}

void machineCommands(NimBLEConnInfo &peer)
{
    NimBLEConnInfo stranger{0x235, false};
    for (auto *stream : {&tx(), &status(), &scaleSetting(), &activity(), &doseSetting(), &history()})
    {
        if (stream != &tx()) assert(stream->read(stranger).empty());
        stream->subscribe(stranger, 1);
    }
    auto &commands = characteristic("6E40000F");
    assert(commands.read(stranger).empty());
    commands.readEvent(stranger);
    assert(commands.value == Bytes{0});
    assert(!characteristic("6E400005").read(stranger).empty());
    assert(commands.read(peer) == (Bytes{1, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0}));
    const Bytes settingsRequest{1, 1, 1, 0, 0, 0, 1, 0, 0, 0};
    commands.write(stranger, settingsRequest);
    commands.writeEvent(settingsRequest.data(), settingsRequest.size(), stranger);
    commands.write(peer, {1, 1, 1});
    assert(commands.read(peer).back() == uint8_t(protocol::Result::Invalid));
    commands.write(peer, Bytes(protocol::requestLimit + 1, 1));
    assert(commands.read(peer).back() == uint8_t(protocol::Result::Invalid));
    commands.write(peer, settingsRequest);
    assert(commands.read(peer).back() == uint8_t(protocol::Result::Pending));
    stranger.encrypted = true;
    assert(commands.read(stranger) == Bytes{0});
    commands.write(stranger, settingsRequest);
    commands.write(peer, {1, 1, 1, 0, 0, 0, 3, 0, 0, 0});
    protocol::Request request;
    assert(takeProtocolRequest(request) == 1 && request.size == settingsRequest.size());
    assert(Bytes(request.bytes.begin(), request.bytes.begin() + request.size) == settingsRequest);
    publishProtocolReply(protocol::hello(9)); // A result from a disconnected session arrived late.
    assert(commands.read(peer).back() == uint8_t(protocol::Result::Pending));
    publishProtocolReply(protocol::replyTo(request, protocol::Result::Ok));
    assert(commands.read(peer).back() == uint8_t(protocol::Result::Ok));
    commands.write(peer, settingsRequest); // Disconnect in liveConnection() discards it.
}

void checkLogFragments()
{
    const auto &packets = tx().notifications;
    assert(packets.size() == 3);
    assert(packets[0].at == 245 && packets[1].at == 260 && packets[2].at == 275);
    assert(std::string(packets[0].bytes.begin(), packets[0].bytes.end()) == "0123456789abcdefghij");
    assert(std::string(packets[1].bytes.begin(), packets[1].bytes.end()) == "ABCDEFGHIJKLMNOPQRST");
    assert(std::string(packets[2].bytes.begin(), packets[2].bytes.end()) == "!tail");
    assert(updatePolls == std::vector<uint64_t>{260});
}

void checkSnapshotNotifications(NimBLEConnInfo &peer, const Published &second)
{
    auto statusBytes = status().value;
    statusBytes[1] = 0x69;
    statusBytes[5] = statusBytes[6] = 10;
    auto fullStatus = statusBytes;
    fullStatus[0] = 2;
    fullStatus[5] = 11;
    fullStatus[6] = 255;
    auto scaleBytes = Bytes(second.scale.begin(), second.scale.end());
    auto activityBytes = scaleBytes;
    activityBytes.insert(activityBytes.end(), {2, 3});
    const auto doseBytes = Bytes(second.doses.begin(), second.doses.end());
    for (const auto &[c, bytes] : {std::pair{&status(), statusBytes}, std::pair{&statusV2(), fullStatus}, std::pair{&scaleSetting(), scaleBytes},
                                  std::pair{&activity(), activityBytes}, std::pair{&doseSetting(), doseBytes},
                                  std::pair{&history(), Bytes{1, 0x21, 0x43, 6, 3, 2, 0x81, 0}}})
    {
        assert(c->notifications.size() == 1 && c->notifications[0].at == 260);
        assert(c->notifications[0].peer == peer.handle && c->notifications[0].bytes == bytes && c->value != bytes);
    }
    readFaults(peer, statusBytes);
    assert(statusV2().read(peer) == fullStatus);
    assert(doseSetting().read(peer) == doseBytes);
}

void liveConnection()
{
    resetBoot();
    fake::tickOrigin = UINT32_MAX - 249;
    startBle();
    NimBLEConnInfo peer;
    Published first{{0x5A, 1, {2, 3, 0x1234, 0x10000, true}, {4, 5, 0x4711, 0x8221},
                     false, 2, scale::Phase::Settling, true},
                    {1, 7, 0, 42}, {1, 9, 0, 44}};
    Published second = first;
    second.machine.flags = 0x69;
    second.machine.one.cycle = 11;
    second.machine.two.cycle = 255;
    second.scale[3] = 0xA5;
    second.doses[0] = 2;
    second.doses[24] = 0x7A;
    shots::Log log;
    log.boot = 0x4321;
    for (uint32_t seq : {0x81020304U, 0x81020305U})
        log.records[seq % log.records.size()].seq = seq;

    fake::at(5, [&log] { publishHistory(log); });
    fake::at(10, [&first] {
        assert(!NimBLEDevice::advertising.started && started.empty());
        publishSnapshot(first);
    });
    fake::at(20, [&peer, &first] {
        checkInitialConnection(peer, first);
        logLine("ignored before subscribe");
        machineCommands(peer);
        for (auto *c : {&tx(), &status(), &scaleSetting(), &activity(), &doseSetting(), &history()})
            c->subscribe(peer, 1);
        statusV2().subscribe(peer, 1);
        auto page = history().read(peer);
        assert(page.size() == 68 && page[7] == 2);
        history().write(peer, {1, 4, 3, 2, 0x81});
        history().write(peer, {1, 5, 3, 2});
        history().write(peer, {2, 5, 3, 2, 0x81});
        page = history().read(peer);
        assert(page.size() == 38 && (Bytes(page.begin(), page.begin() + 12) ==
                                    Bytes{1, 0x21, 0x43, 5, 3, 2, 0x81, 1, 5, 3, 2, 0x81}));
    });
    // The 250 ms status deadline lands between the first two log fragments,
    // across tick rollover. A duplicate CCCD write must retain the partial line.
    fake::at(245, [] { logLine("0123456789abcdefghijABCDEFGHIJKLMNOPQRST!tail"); });
    fake::at(250, [&peer] { tx().subscribe(peer, 1); });
    fake::at(255, [&second, &log] {
        publishSnapshot(second);
        constexpr uint32_t seq = 0x81020306U;
        log.records[seq % log.records.size()].seq = seq;
        publishHistory(log);
    });
    fake::at(280, [&peer, &second] {
        checkLogFragments();
        checkSnapshotNotifications(peer, second);
        logLine("drop remainder after disconnect");
    });
    fake::at(295, [&peer] {
        scaleSetting().write(peer, {2, 17, 3, 4, 5, 6, 7, 8, 9, 10, 11});
        doseSetting().write(peer, {2, 19, 4, 8});
        backflushSetting().write(peer, {1, 74, 8});
        NimBLEDevice::server.disconnect(peer);
        protocol::Request request;
        assert(!takeProtocolRequest(request));
        auto &commands = characteristic("6E40000F");
        assert(commands.read(peer) == (Bytes{1, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0}));
        commands.write(peer, {1, 1, 1, 0, 0, 0, 1, 0, 0, 0});
        assert(commands.read(peer).back() == uint8_t(protocol::Result::Stale));
        scale::Request scaleRequest;
        doses::Request doseRequest;
        assert(!takeScaleRequest(scaleRequest) && !takeDoseRequest(doseRequest) && !backflushMailbox.take().pending);
        assert(otaDisconnects == std::vector<uint16_t>{0x234} && networkDisconnects == 1);
        tx().subscribe(peer, 1);
        logLine("new session");
        const auto page = history().read(peer);
        assert(page.size() == 98 && page[7] == 3 && page[8] == 4);
    });
    fake::at(520, [&peer] {
        const auto &packets = tx().notifications;
        assert(packets.size() == 5 && packets[3].at == 290 && packets[4].at == 305);
        assert(std::string(packets[4].bytes.begin(), packets[4].bytes.end()) == "new session");
        assert((updatePolls == std::vector<uint64_t>{260, 510}));
        for (auto *c : {&status(), &scaleSetting(), &activity(), &doseSetting(), &history()})
        {
            // Disconnect must stop periodic notifications from the first session.
            assert(c->notifications.size() == 1);
            c->subscribe(peer, 1);
        }
    });
    fake::at(770, [&peer] {
        assert(history().notifications.size() == 1);
        for (auto *c : {&status(), &scaleSetting(), &activity(), &doseSetting()})
            assert(c->notifications.size() == 2 && c->notifications.back().at == 760);
        tx().subscribe(peer, 0);
        NimBLEDevice::server.disconnect(peer); // No log subscription to advance on this disconnect.
        NimBLEConnInfo other{0x235, true};
        status().subscribe(peer, 1);
        status().subscribe(other, 0); // An unrelated unsubscribe must leave the owner alone.
        activity().subscribe(other, 1); // Link encryption drops before the periodic send.
        assert(characteristic("6E40000F").read(peer).size() == 11);
    });
    fake::at(1020, [&peer] {
        assert(status().notifications.size() == 3 && status().notifications.back().peer == peer.handle);
        assert(activity().notifications.size() == 2);
        NimBLEConnInfo other{0x235, true};
        NimBLEDevice::server.disconnect(other);
        assert(characteristic("6E40000F").read(peer)[2] == 3);
        auto &server = NimBLEDevice::server;
        server.disconnect(peer);
        peer.encrypted = server.firstPeerEncrypted = false;
        status().subscribe(peer, 1);
        other.encrypted = false;
        status().subscribe(other, 1); // A second unencrypted peer cannot take the pending stream.
    });
    fake::at(1270, [&peer] {
        assert(status().notifications.size() == 3);
        peer.encrypted = NimBLEDevice::server.firstPeerEncrypted = true;
    });
    fake::at(1520, [&peer] {
        assert(status().notifications.size() == 4 && status().notifications.back().peer == peer.handle);
        assert(status().notifications.back().at == 1510); // No second CCCD write is needed.
    });
    stop(1521);
    runTask();
}
} // namespace

void appLog(const char *subsystem, const char *format, ...)
{
    assert(std::string(subsystem) == "BLE");
    char message[128];
    va_list args;
    va_start(args, format);
    std::vsnprintf(message, sizeof(message), format, args);
    va_end(args);
    logs.emplace_back(message);
}

void firmwareUpdate::start(NimBLEService *service)
{
    assert(service->uuid == serviceId && !NimBLEDevice::advertising.started);
    service->createCharacteristic("6E400008-B5A3-F393-E0A9-E50E24DCCA9E", NIMBLE_PROPERTY::READ);
    service->createCharacteristic("6E400009-B5A3-F393-E0A9-E50E24DCCA9E", NIMBLE_PROPERTY::WRITE);
    started.emplace_back("ota");
}

void network::start(NimBLEService *service, const char *deviceName, const char *factoryId)
{
    assert(service->uuid == serviceId && !NimBLEDevice::advertising.started && std::string(deviceName) == name);
    assert(std::string(factoryId) == "12A004BC00FE");
    for (const auto *uuid : {"6E40000A-B5A3-F393-E0A9-E50E24DCCA9E", "6E40000B-B5A3-F393-E0A9-E50E24DCCA9E",
                             "6E400011-B5A3-F393-E0A9-E50E24DCCA9E", "6E400010-B5A3-F393-E0A9-E50E24DCCA9E"})
        service->createCharacteristic(uuid, NIMBLE_PROPERTY::READ);
    started.emplace_back("network");
}

void firmwareUpdate::advertising() { started.emplace_back("advertising"); }
void firmwareUpdate::publishPending() { updatePolls.push_back(fake::now); }
void firmwareUpdate::disconnected(uint16_t connection) { otaDisconnects.push_back(connection); }
void network::disconnected() { ++networkDisconnects; }
void scale::startClient(bool dual)
{
    assert(dual == (groupCount == 2));
    started.emplace_back("scale");
}

int main()
{
    bootFailures();
    liveConnection();
}
