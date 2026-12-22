#include "ble/ScaleClient.h"
#include "ble/scales/acaia.h"
#include "ble/scales/bookoo.h"
#include "ble/scales/felicitaScale.h"
#include <NimBLEDevice.h>
#include <cassert>
#include <span>
#include <type_traits>

using NimBLEDevice::client;
using NimBLEDevice::scan;
using scale::ClientSlot;
using scale::Driver;
using scale::Link;
using scale::pollClient;
using scale::selectClientScale;
using scale::selectClientScales;

void scale::invalidateScale(ClientSlot slot) { ++readingValidity(slot).generation; }

static constexpr char acaiaService[] = "49535343-fe7d-4ae5-8fa9-9fafd205e455";
static constexpr char acaiaWeight[] = "49535343-1e4d-4bd9-ba61-23c647249616";
static constexpr char acaiaCommand[] = "49535343-8841-43f4-a8d4-ecbe34729bb3";
static constexpr NimBLEAddress primary{{0x63, 0xa1, 0x4e, 0x03, 0xaa, 0xf1}, 1};
static constexpr NimBLEAddress other{{0x63, 0xa1, 0x4e, 0x03, 0xaa, 0xf2}, 1};
static constexpr NimBLEAddress publicAlias{primary.bytes, 0};

static void advertise(const char *name, NimBLEAddress address, bool connectable = true)
{
    NimBLEAdvertisedDevice device{name, connectable, address};
    scan.callbacks->onResult(&device);
}

static void runUntil(auto done, unsigned worker = 0)
{
    for (int steps = 0; !done(); ++steps)
    {
        assert(steps < 1000);
        fake::step(worker);
    }
}

static void assign(Driver driver, NimBLEAddress address = primary)
{
    assert(pollClient(false).link == Link::Off);
    runUntil([&] { return selectClientScale(scale::Identity{address.bytes, address.type, driver}); });
}

static void connectScale(const char *name, const char *service, const char *weight, const char *command = "",
                         NimBLEAddress address = primary)
{
    assert(pollClient(true).link == Link::Scanning);
    runUntil([] { return scan.isScanning(); });
    advertise(name, address);
    advertise("Felicita Arc", other); // A second result cannot replace the selected peer.
    runUntil([] { return client && client->connecting; });
    assert(client->address == address);
    // Only the main thread can release the stalled connect, after polling.
    for (int i = 0; i < 10; ++i)
        assert(pollClient(true).link == Link::Connecting);
    client->service.id = service;
    client->service.weightId = weight;
    client->service.commandId = command;
    runUntil([] { return client && client->service.weight.notify; });
    assert(pollClient(true).link == Link::Connecting); // No synthetic zero.
}

static void disconnectScale()
{
    const auto last = pollClient(true);
    client->disconnect();
    assert(!last.current());
    assert(pollClient(true).link == Link::Scanning);
}

static void deliver(std::span<uint8_t> packet, NimBLEClient *peer = client)
{
    ++fake::now;
    auto &weight = peer->service.weight;
    weight.notify(&weight, packet.data(), packet.size(), true);
}

static scale::Sample notify(std::span<uint8_t> packet, uint32_t token = 0)
{
    deliver(packet);
    return pollClient(true, token);
}

static void expectTare(NimBLERemoteCharacteristic &command, const std::vector<uint8_t> &expected,
                       std::span<uint8_t> report, uint32_t token)
{
    command.lastWrite.clear(); // Ignore handshake writes.
    command.stallWrite = true;
    assert(pollClient(true, token).tareId == 0);
    fake::step();
    assert(command.lastWrite == expected);
    // Even a fresh notification during a stalled write predates the tare.
    const auto during = notify(report, token);
    assert(during.at == millis() && during.tareId == 0);
    for (int i = 0; i < 10; ++i)
        assert(pollClient(true, token).tareId == 0);
    fake::step();
    assert(pollClient(true, token).tareId == 0);
    command.lastWrite.clear();
    fake::step();
    assert(command.lastWrite.empty()); // Same token must not repeat the write.
    assert(notify(report, token).tareId == token);

    command.stallWrite = false;
    command.failWrite = true;
    assert(pollClient(true, token + 1).tareId == token);
    fake::step();
    assert(command.lastWrite == expected);
    assert(pollClient(true, token + 1).link == Link::Scanning);
    runUntil([] { return !client; });
}

static void expectWeight(std::span<uint8_t> packet, int tenths)
{
    const auto sample = notify(packet);
    assert(sample.link == Link::Ready && sample.tenths == tenths && sample.at == millis());
}

static void expectIgnored(std::span<uint8_t> packet)
{
    const auto before = pollClient(true);
    const auto after = notify(packet);
    assert(after.link == before.link && after.tenths == before.tenths && after.at == before.at);
}

template<class Driver>
static void expectConnectFailures(const char *name, const NimBLERemoteService &service)
{
    enum class Failure { Allocate, Connect, LinkLost, NoService, NoWeight, NoCommand, NoNotify, Subscribe };
    NimBLEAdvertisedDevice device{name};
    Driver driver{DiscoveredDevice(&device)};
    assert(!driver.tare());
    for (auto failure : {Failure::Allocate, Failure::Connect, Failure::LinkLost, Failure::NoService,
                         Failure::NoWeight, Failure::NoCommand, Failure::NoNotify, Failure::Subscribe})
    {
        auto &next = NimBLEDevice::nextClient;
        next.service = service;
        switch (failure)
        {
        case Failure::Allocate: NimBLEDevice::failCreateClient = true; break;
        case Failure::Connect: next.failConnect = true; break;
        case Failure::LinkLost: next.retiring = true; break;
        case Failure::NoService: next.service.id.clear(); break;
        case Failure::NoWeight: next.service.weightId.clear(); break;
        case Failure::NoCommand:
            if (service.commandId.empty()) continue;
            next.service.commandId.clear();
            break;
        case Failure::NoNotify: next.service.weight.notifiable = false; break;
        case Failure::Subscribe: next.service.weight.failSubscribe = true; break;
        }
        assert(!driver.connect());
        NimBLEDevice::failCreateClient = false;
        if (failure == Failure::LinkLost)
        {
            // Don't replace the connection or free its callbacks while the handle retires.
            auto *retiring = client;
            assert(driver.cleanupPending() && !driver.connect() && client == retiring);
            client->retiring = false;
        }
        driver.disconnect();
        driver.disconnect();
        assert(!driver.cleanupPending() && !client);
    }
    NimBLEDevice::nextClient.service = service;
    assert(driver.connect());
    auto *connected = client;
    assert(driver.connect() && client == connected);
    assert((client->exchangeMtu == !std::is_same_v<Driver, BookooScales>));
    client->disconnect(); // No disconnect callback was supplied by this caller.
    assert(!driver.isConnected() && !driver.tare());
    driver.update();
}

static void driverContracts()
{
    expectConnectFailures<AcaiaScales>("Lunar", {acaiaService, acaiaWeight, acaiaCommand, {}, {}});
    expectConnectFailures<BookooScales>("BOOKOO_SC", {"0FFE", "FF11", "FF12", {}, {}});
    expectConnectFailures<FelicitaScale>("Felicita Arc", {"FFE0", "FFE1", "", {}, {}});

    static int readings;
    for (auto name : {"", "Felicita Arc"})
    {
        NimBLEAdvertisedDevice device{name};
        FelicitaScale driver{DiscoveredDevice(&device)};
        auto &next = NimBLEDevice::nextClient;
        next.service = {"FFE0", "FFE1", "", {}, {}};
        next.service.weight.responseOnly = *name != '\0';
        assert(driver.connect());
        auto &data = client->service.weight;
        if (data.responseOnly)
            assert(data.lastWrite.empty()); // Never wake with a blocking, acknowledged write.
        else
            assert(data.lastWrite == std::vector<uint8_t>{'2'});
        uint8_t packet[18] = {1, 2, '+', '0', '0', '1', '2', '5', '0', 'g', ' '};
        readings = 0;
        data.notify(&data, packet, sizeof(packet), true); // Safe before any callback is installed.
        driver.setWeightUpdatedCallback([](float grams) { assert(grams == 12.5f || grams == 13.5f); ++readings; }, true);
        data.notify(&data, packet, sizeof(packet), true);
        assert(readings == 0);
        packet[6] = '3';
        data.notify(&data, packet, sizeof(packet), true);
        assert(readings == 1);
        client->disconnect();
    }
}

static void dualRadioContracts()
{
    constexpr auto second = ClientSlot::Secondary;
    const scale::Identity shared{primary.bytes, primary.type, Driver::Felicita};
    const scale::Identity right{other.bytes, other.type, Driver::Bookoo};
    auto &peers = NimBLEDevice::clients;
    NimBLEDevice::phoneConnected = true;

    pollClient(false);
    runUntil([&right] { return selectClientScales(std::nullopt, right); });
    assert(!selectClientScales(shared, shared));
    pollClient(second, true);
    assert(!selectClientScales(shared, std::nullopt));
    pollClient(second, false);
    assert(selectClientScales(shared, std::nullopt));
    assign(Driver::Felicita);
    assert(!selectClientScale(second, shared));
    // A different driver name must not turn one physical peer into two connections.
    assert(!selectClientScale(second, scale::Identity{primary.bytes, primary.type, Driver::Acaia}));
    // BLE public and random addresses remain distinct even when their bytes match.
    assert(selectClientScale(second, scale::Identity{publicAlias.bytes, publicAlias.type, Driver::Bookoo}));
    assert(selectClientScale(second, std::nullopt));
    pollClient(second, true);
    fake::step(1);
    assert(!scan.isScanning() && peers.empty());
    connectScale("Arc", "FFE0", "FFE1");
    auto *leftPeer = client;
    assert(!selectClientScales(right, shared));
    fake::step(1);
    assert(peers.size() == 1 && leftPeer->isConnected()); // Shared assignment uses one link.
    assert(pollClient(second, false).link == Link::Off);
    assert(selectClientScale(second, right)); // The primary connection doesn't block assignment on the spare slot.

    pollClient(second, true);
    runUntil([] { return scan.isScanning(); }, 1);
    advertise("Bookoo", primary);
    fake::step(1);
    assert(peers.size() == 1 && scan.isScanning());
    advertise("Bookoo", other);
    runUntil([&] { return peers.size() == 2 && client->connecting; }, 1);
    auto *rightPeer = client;
    assert(rightPeer->address == other);
    rightPeer->service = {"0FFE", "FF11", "FF12", {}, {}};
    runUntil([&] { return bool(rightPeer->service.weight.notify); }, 1);
    assert(leftPeer->isConnected() && rightPeer->isConnected() && NimBLEDevice::phoneConnected);
    assert(!NimBLEDevice::createClient(publicAlias)); // Three occupied controller links.

    uint8_t leftWeight[18] = {1, 2, '+', '0', '0', '4', '7', '0', '0', ' ', 'g'}; // 47.00 g
    uint8_t rightWeight[20] = {3, 0x0b, 0, 0, 0, 0, '+', 0, 1, 244}; // 5.00 g
    rightWeight[19] = 0xd6;
    deliver(leftWeight, leftPeer);
    deliver(rightWeight, rightPeer);
    assert(pollClient(true, 77).tenths == 470);
    assert(pollClient(second, true, 123).tenths == 50);
    leftPeer->service.weight.stallWrite = true;
    fake::step(); // The primary tare is still waiting for GATT.
    fake::step(1);
    deliver(rightWeight, rightPeer);
    assert(pollClient(second, true, 123).tareId == 123);
    assert(pollClient(true, 77).tareId == 0);
    scale::cancelTare(second);
    fake::step();
    leftPeer->service.weight.stallWrite = false;
    deliver(leftWeight, leftPeer);
    const auto leftBefore = pollClient(true, 77);
    const auto rightBefore = pollClient(second, true);
    assert(leftBefore.tareId == 77 && leftBefore.current() && rightBefore.current());

    // Overflow and disconnect on the right revoke only its readings.
    for (size_t i = 0; i <= capacity; ++i) deliver(rightWeight, rightPeer);
    assert(!rightBefore.current() && leftBefore.current());
    assert(pollClient(second, true).link == Link::Stale);
    deliver(rightWeight, rightPeer);
    const auto rightReady = pollClient(second, true);
    assert(rightReady.link == Link::Ready && rightReady.current());
    rightPeer->disconnect();
    assert(!rightReady.current() && leftBefore.current());
    assert(pollClient(second, true).link == Link::Scanning);

    // The phone and left scale stay connected while the right scans and its connect blocks.
    runUntil([] { return scan.isScanning(); }, 1);
    advertise("Bookoo", other);
    runUntil([&] { return peers.size() == 2 && client->connecting; }, 1);
    assert(client->address == other && leftPeer->isConnected() && NimBLEDevice::phoneConnected);
    client->service = {"0FFE", "FF11", "FF12", {}, {}};
    deliver(leftWeight, leftPeer);
    fake::step();
    const auto leftStillReady = pollClient(true, 77);
    assert(leftStillReady.link == Link::Ready && leftStillReady.current() && leftStillReady.tareId == 77);
    fake::step(1);
    assert(pollClient(second, true).link == Link::Connecting);
    deliver(rightWeight, client);
    const auto reconnected = pollClient(second, true);
    assert(reconnected.link == Link::Ready && reconnected.tenths == 50 && reconnected.tareId == 0 && reconnected.current());

    // The secondary goes to sleep and starts looking while the primary is still weighing a shot.
    pollClient(second, false);
    runUntil([&] { return peers.size() == 1; }, 1);
    pollClient(second, true);
    runUntil([] { return scan.isScanning(); }, 1);
    advertise("Arc", primary);
    fake::step(1);
    assert(peers.size() == 1 && leftPeer->isConnected() && scan.isScanning());
    leftPeer->disconnect();
    assert(!leftStillReady.current() && pollClient(true, 0, false).link == Link::Scanning);
    const auto lostAt = millis();
    // Give the new advertisement only to the secondary's existing scan, before primary cleanup runs.
    advertise("Arc", primary);
    runUntil([&] {
        fake::step(1);
        return client && client->connecting;
    });
    assert(millis() - lostAt < 5000 && client->address == primary && peers.size() == 1 && NimBLEDevice::phoneConnected);
    assert(scan.duplicates); // Do not let the earlier advertisement suppress recovery on hardware.
    client->service = {"FFE0", "FFE1", "", {}, {}};
    runUntil([] { return client && client->service.weight.notify; });
    deliver(leftWeight);
    const auto recoveredPrimary = pollClient(true, 0, false);
    assert(recoveredPrimary.link == Link::Ready && recoveredPrimary.tenths == 470 && recoveredPrimary.tareId == 0);
    assert(pollClient(second, true).link == Link::Scanning);
    pollClient(false);
    pollClient(second, false);
    runUntil([&] {
        fake::step(1);
        return selectClientScales(right, shared);
    });
    assert(peers.empty() && !scan.isScanning() && NimBLEDevice::phoneConnected);
    assert(selectClientScales(std::nullopt, std::nullopt));
}

static void scanAndSelection()
{
    failQueueCreate = true;
    scale::startClient();
    assert(!fake::taskCount);
    assert(pollClient(true).link == Link::Off && !deletedQueues);
    failQueueCreate = false;
    failTaskCreate = true;
    scale::startClient();
    assert(!fake::taskCount && deletedQueues == 1 && pollClient(true).link == Link::Off);
    failTaskCreate = false;
    // The assignment may be loaded before the worker starts.
    assert(selectClientScale(std::nullopt));
    scale::startClient(true);
    assert(pollClient(false).link == Link::Off);
    assert(pollClient(true).link == Link::Scanning);
    assert(!selectClientScale(scale::Identity{primary.bytes, primary.type, Driver::Acaia}));
    advertise("Lunar", primary);
    fake::step();
    assert(!scan.isScanning() && !client);

    assign(Driver::Acaia);
    scan.failStart = true;
    pollClient(true);
    fake::step();
    assert(!scan.isScanning() && pollClient(true).link == Link::Scanning);
    scan.failStart = false;
    runUntil([] { return scan.isScanning(); });
    advertise("Lunar", other);
    advertise("Lunar II", other);
    advertise("Lunar", publicAlias);
    advertise("Lunar", primary, false);
    fake::step();
    assert(scan.isScanning() && !client);
    scan.stop(); // A scan window can expire with no compatible advertisement.
    fake::step();
    assert(!scan.isScanning() && pollClient(true).link == Link::Scanning);
    runUntil([] { return scan.isScanning(); });
    assert(pollClient(false).link == Link::Off);
    assert(!selectClientScale(std::nullopt)); // The active scan has not stopped yet.
    fake::step();
    assert(!scan.isScanning());
    pollClient(true);
    runUntil([] { return scan.isScanning(); });
    advertise("Lunar", primary);
    runUntil([] { return client && client->connecting; });
    client->failConnect = true;
    fake::step();
    assert(!client && pollClient(true).link == Link::Scanning);
    runUntil([] { return scan.isScanning(); });
    advertise("Lunar", primary);
    pollClient(false);
    fake::step();
    assert(!client && !scan.isScanning());
}

static void searchContracts()
{
    const auto names = [] {
        std::vector<std::string> list;
        const auto results = scale::searchResults();
        for (unsigned i = 0; i < results.count; ++i)
        {
            const auto &name = results.scales[i].name;
            list.emplace_back(name.begin(), std::find(name.begin(), name.end(), '\0'));
        }
        return list;
    };
    using Names = std::vector<std::string>;
    const auto searching = [] { return scan.isScanning() && scan.active; };

    pollClient(true);
    runUntil([] { return scan.isScanning(); });
    assert(!scan.active);
    pollClient(false);
    scale::searchClient(true); // Interrupts the passive scan for the saved scale.
    fake::step();
    assert(!scan.isScanning());
    runUntil(searching);
    advertise("Kitchen TV", other);
    advertise("", other);
    advertise("My BOOKOO_SC", other);
    advertise("BOOKOO_SC", other, false);
    assert(names().empty());
    advertise("BOOKOO_SC 123456", primary);
    advertise("BOOKOO_SC 123456", primary);
    advertise("felicita arc\x7f", other);
    advertise("Lunar\xff hidden", publicAlias);
    assert((names() == Names{"BOOKOO_SC 123456", "felicita arc", "Lunar"}));
    const auto results = scale::searchResults();
    assert((results.scales[0].identity == scale::Identity{primary.bytes, primary.type, Driver::Bookoo}));
    assert((results.scales[1].identity == scale::Identity{other.bytes, other.type, Driver::Felicita}));
    assert((results.scales[2].identity == scale::Identity{publicAlias.bytes, publicAlias.type, Driver::Acaia}));
    fake::step();
    scale::searchClient(true); // Renewing a search keeps its results.
    assert(searching() && !client); // Finding the saved scale does not connect to it.
    assert(selectClientScale(results.scales[0].identity)); // Pairing need not wait for the scan.
    scan.stop(); // The search outlives one scan window.
    fake::step();
    runUntil(searching);
    assert(names().size() == 3);
    scale::searchClient(false);
    fake::step();
    assert(!scan.isScanning() && !client);

    scale::searchClient(true);
    assert(names().empty());
    runUntil(searching);
    auto address = other;
    for (const char *name : {"ACAIA with a very long name", "Pearl", "Pyxis", "Cinco", "Proch", "Lunar", "Acaia"})
    {
        ++address.bytes[0];
        advertise(name, address);
    }
    assert((names() == Names{"ACAIA with a very lo", "Pearl", "Pyxis", "Cinco", "Proch", "Lunar"}));
    scale::searchClient(false);
    fake::step();
    connectScale("BOOKOO_SC", "0FFE", "FF11", "FF12");
    pollClient(false);
    runUntil([] { return !client; });
    assign(Driver::Acaia);
}

int main()
{
    driverContracts();
    scanAndSelection();
    searchContracts();
    uint8_t grams[] = {0xef, 0xdd, 8, 3, 90, 2, 5, 90};
    uint8_t ounces[] = {0xef, 0xdd, 8, 3, 90, 5, 8, 90};
    uint8_t weight[] = {0xef, 0xdd, 0x0c, 8, 5, 0xd2, 4, 0, 0, 1, 0, 0xdb, 9};
    uint8_t timer[] = {0xef, 0xdd, 0x0c, 12, 5, 0xd7, 4, 0, 0, 2, 2, 7, 1, 2, 3, 0xee, 15};
    NimBLEDevice::nextClient.service.command.notifiable = false;
    connectScale("Renamed scale", acaiaService, acaiaWeight, acaiaCommand);
    assert(!client->service.command.notify);
    expectIgnored(weight);
    client->service.command.lastWrite.clear();
    pollClient(true, 101); // No valid reading yet.
    fake::step();
    assert(client->service.command.lastWrite.empty());
    scale::cancelTare(ClientSlot::Primary);
    notify(grams);
    expectWeight(weight, 1234);
    expectIgnored({weight, 0});
    uint8_t invalidEvent[] = {0xef, 0xdd, 0x0c, 1, 1, 0}; // Missing event ID.
    uint8_t otherEvent[] = {0xef, 0xdd, 0x0c, 2, 4, 2, 4};
    uint8_t shortWeight[] = {0xef, 0xdd, 0x0c, 2, 5, 2, 5};
    uint8_t invalidPrecision[] = {0xef, 0xdd, 0x0c, 8, 5, 0xd2, 4, 0, 0, 5, 0, 0xdf, 9};
    uint8_t shortStatus[] = {0xef, 0xdd, 8, 2, 90, 2, 90};
    for (std::span<uint8_t> packet : std::initializer_list<std::span<uint8_t>>{
             invalidEvent, otherEvent, shortWeight, invalidPrecision, shortStatus})
        expectIgnored(packet);
    uint8_t wholeGrams[] = {0xef, 0xdd, 0x0c, 8, 5, 123, 0, 0, 0, 0, 0, 131, 5};
    uint8_t milligrams[] = {0xef, 0xdd, 0x0c, 8, 5, 0xd2, 4, 0, 0, 3, 0, 0xdd, 9};
    uint8_t tenthMilligrams[] = {0xef, 0xdd, 0x0c, 8, 5, 0xd2, 4, 0, 0, 4, 0, 0xde, 9};
    expectWeight(wholeGrams, 1230);
    expectWeight(milligrams, 12);
    expectWeight(tenthMilligrams, 1);
    uint8_t splitHeader[] = {0xef, 0, 0xef}; // Junk followed by a split valid header.
    expectIgnored(splitHeader);
    expectWeight({weight + 1, sizeof(weight) - 1}, 1234);
    fake::now += 2000;
    pollClient(true, 101); // Stale readings cannot authorize a tare.
    fake::step();
    assert((client->service.command.lastWrite == std::vector<uint8_t>{0xef, 0xdd, 6, 0, 0, 0}));
    const auto afterGap = notify(weight, 101);
    assert(afterGap.link == Link::Ready && afterGap.interrupted && afterGap.tareId == 0);
    assert(notify(weight, 101).tareId == 0);
    scale::cancelTare(ClientSlot::Primary);
    std::vector<uint8_t> joined(std::begin(weight), std::end(weight));
    joined.back() ^= 1;
    joined.insert(joined.end(), std::begin(ounces), std::end(ounces));
    assert(notify(joined).link == Link::Stale); // Bad checksum must not delay the unit change.
    expectIgnored(weight);
    notify(grams);
    expectWeight(timer, -124);
    weight[2] = 0x07;
    expectIgnored(weight);
    weight[2] = 0x0c;
    expectIgnored({weight, 12});
    expectWeight({weight + 12, 1}, 1234); // Complete the split frame.
    // 700.00 g is 70000 = 0x011170 at two decimals. It needs the third value byte.
    uint8_t heavy[] = {0xef, 0xdd, 0x0c, 8, 5, 0x70, 0x11, 1, 0, 2, 0, 0x7b, 0x16};
    expectWeight(heavy, 7000);
    // A corrupt length byte claims 23 bytes and would swallow the next frame.
    std::vector<uint8_t> swallowed(std::begin(weight), std::end(weight));
    swallowed[3] = 18;
    swallowed.insert(swallowed.end(), std::begin(heavy), std::end(heavy));
    expectWeight(swallowed, 7000);
    expectWeight(weight, 1234); // Nothing of the corrupt frame is left behind.
    expectTare(client->service.command, {0xef, 0xdd, 0x04, 0, 0, 0}, weight, 101);

    connectScale("ACAIA", "00001820-0000-1000-8000-00805f9b34fb", "00002a80-0000-1000-8000-00805f9b34fb");
    notify(grams);
    expectWeight(weight, 1234);
    expectWeight({weight + 3, 10}, 1234); // Unchanged weight still refreshes the timestamp.
    uint8_t notWeight[10] = {8, 4, 0xd2, 4, 0, 0, 1, 0, 0xdb, 8};
    expectIgnored(notWeight); // A headerless non-weight event isn't a reading.
    uint8_t splitZero[] = {0xef, 0xdd, 0x0c, 8, 5, 0, 0, 0, 0, 1, 0, 9, 5};
    deliver({splitZero, 12});
    const auto beforeTare = pollClient(true, 103);
    fake::step();
    const auto partial = notify({splitZero + 12, 1}, 103);
    assert(partial.at == beforeTare.at && partial.tareId == 0);
    assert(notify(splitZero, 103).tareId == 103);
    expectWeight({timer + 3, 14}, -124);
    weight[5] ^= 1;
    expectIgnored({weight + 3, 10});
    expectIgnored({timer + 3, 10});
    disconnectScale();
    assert(notify(timer).link == Link::Scanning); // Before the worker runs cleanup.

    assign(Driver::Bookoo, other);
    assert(pollClient(true).link == Link::Scanning);
    runUntil([] { return scan.isScanning(); });
    advertise("BOOKOO_SC", primary); // The old address no longer matches, even with the new scale's name.
    fake::step();
    assert(!client && scan.isScanning());
    connectScale("", "0FFE", "FF11", "FF12", other);
    assert(!client->exchangeMtu); // The Bookoo workaround follows the driver, even with no name.
    uint8_t bookoo[20] = {3, 0x0b, 0, 0, 0, 0, '-', 1, 2, 3};
    bookoo[19] = 0x25;
    expectWeight(bookoo, -6605);
    expectIgnored({bookoo, 19});
    bookoo[19] ^= 1;
    expectIgnored(bookoo);
    bookoo[1] = 0x0a; // A system message with a valid checksum.
    expectIgnored(bookoo);
    bookoo[0] = 4;
    bookoo[1] = 0x0b;
    bookoo[19] = 0x22; // An unknown product, with a valid checksum and weight message ID.
    expectIgnored(bookoo);
    uint8_t zero[20] = {3, 0x0b, 0, 0, 0, 0, '+'};
    zero[19] = 0x23;
    const auto authorized = notify(zero);
    ++scale::Sample::pendingLosses;
    assert(!authorized.current());
    --scale::Sample::pendingLosses;
    assert(authorized.current());
    uint8_t boundary[20] = {3, 0x0b, 0, 0, 0, 0, '-', 0, 0, 200};
    boundary[19] = 0xed;
    deliver(boundary);
    assert(authorized.current()); // Exactly -2 g is allowed.
    uint8_t removed[20] = {3, 0x0b, 0, 0, 0, 0, '-', 0, 0x27, 0x10};
    removed[19] = 0x12;
    deliver(removed);
    assert(!authorized.current()); // -100 g must revoke before another poll.
    deliver(zero);
    const auto preTare = pollClient(true, 199);
    // With the guard active, neither side of the revocation can authorize a new tare on this pass.
    assert(preTare.link == Link::Ready && preTare.low == -1000 && preTare.tareId == 0 && preTare.interrupted);
    assert(!authorized.current());
    uint8_t cup[20] = {3, 0x0b, 0, 0, 0, 0, '+', 0, 1, 244};
    cup[19] = 0xd6;
    // The Ultra reports its display unit in byte 5 (01 gram, 02 ounce). Bytes 7-9 stay grams * 100.
    uint8_t gramDisplay[20] = {3, 0x0b, 0, 0, 0, 1, '+', 0, 1, 244};
    gramDisplay[19] = 0xd7;
    expectWeight(gramDisplay, 50);
    uint8_t ounceDisplay[20] = {3, 0x0b, 0, 0, 0, 2, '+', 0, 1, 244};
    ounceDisplay[19] = 0xd4;
    expectWeight(ounceDisplay, 50);
    expectWeight(zero, 0);
    deliver(cup);
    deliver(zero);
    auto burst = pollClient(true);
    assert(burst.high == 50 && burst.low == 0 && burst.tenths == 0);
    fake::now += 999;
    const auto resumed = notify(zero);
    assert(resumed.link == Link::Ready && resumed.interrupted && resumed.at == millis());
    deliver(cup); // A queued high weight expires before the loop polls it.
    fake::now += 999;
    const auto freshLow = notify(zero);
    assert(freshLow.link == Link::Ready && freshLow.interrupted && freshLow.high == 0);
    for (size_t i = 0; i <= capacity; ++i) deliver(zero);
    assert(pollClient(true).link == Link::Stale);
    expectWeight(zero, 0);
    const auto lastReport = millis();
    client->stallDisconnect = true;
    runUntil([] { return pollClient(true).link == Link::Scanning; });
    assert(millis() - lastReport >= 5000 && millis() - lastReport < 5100);
    fake::step();
    assert(!scan.isScanning() && notify(cup).link == Link::Scanning); // Late notification on the retiring client.
    assert(pollClient(false).link == Link::Off);
    fake::step();
    fake::step();
    assert(!scan.isScanning() && client); // Disabling the worker does not discard an outstanding handle.
    assert(!selectClientScale(std::nullopt));
    client->stallDisconnect = false;
    client->disconnect();
    runUntil([] { return !client; });

    connectScale("BOOKOO_SC", "0FFE", "FF11", "FF12", other);
    deliver(cup);
    client->disconnect();
    const auto lost = pollClient(true);
    assert(lost.link == Link::Scanning && lost.interrupted);
    assert(!pollClient(true).interrupted);

    runUntil([] { return scan.isScanning(); });
    advertise("BOOKOO_SC", primary); // Reconnect must never fall back to a namesake.
    fake::step();
    assert(!client && scan.isScanning());
    connectScale("BOOKOO_SC", "0FFE", "FF11", "FF12", other);
    expectWeight(zero, 0);
    pollClient(true, 200);
    fake::step();
    assert(!client->service.command.lastWrite.empty());
    assert(notify(zero, 200).tareId == 200);
    client->service.command.lastWrite.clear();
    // Before water flows, a negative weight is only an offset: it stays a live reading and is tared.
    pollClient(true, 0, false);
    deliver(removed);
    const auto offset = pollClient(true, 0, false);
    assert(offset.link == Link::Ready && offset.tenths == -1000 && offset.current() && !offset.interrupted);
    pollClient(true, 202, false);
    deliver(removed); // Still queued when the tare completes.
    fake::step();
    assert(!client->service.command.lastWrite.empty());
    deliver(zero);
    const auto fresh = pollClient(true, 202, false);
    assert(fresh.tareId == 202 && fresh.low == 0 && fresh.current() && !fresh.interrupted);
    fake::now += 100;
    deliver(zero);
    const auto ready = pollClient(true, 202, false);
    assert(ready.current());
    deliver(removed); // After the last zero, before the next machine poll.
    assert(!ready.current());
    const auto guardedCup = pollClient(true, 202, false);
    assert(guardedCup.tenths == -1000 && guardedCup.current());
    pollClient(true);
    client->service.command.lastWrite.clear();
    expectWeight(cup, 50);
    pollClient(true, 201);
    fake::stallClock = true;
    fake::step(); // Worker has read request 201 and is checking the last report's age.
    scale::cancelTare(ClientSlot::Primary);
    fake::step();
    assert(client->service.command.lastWrite.empty());
    client->service.command.stallWrite = true;
    pollClient(true, 201);
    fake::step();
    assert(!client->service.command.lastWrite.empty());
    deliver(zero);
    deliver(cup); // Even a transient loss of load must invalidate the write.
    fake::step();
    assert(notify(zero, 201).link != Link::Ready);
    runUntil([] { return !client; });
    connectScale("BOOKOO_SC", "0FFE", "FF11", "FF12", other);
    expectWeight(cup, 50);
    client->service.command.lastWrite.clear();
    assert(pollClient(true, 201).tareId == 0); // Cached request from the old stream.
    fake::step();
    assert(client->service.command.lastWrite.empty() && notify(cup, 201).tareId == 0);
    expectTare(client->service.command, {0x03, 0x0a, 0x01, 0, 0, 0x08}, cup, 203);

    assign(Driver::Felicita);
    connectScale("", "FFE0", "FFE1");
    assert(client->service.weight.lastWrite == std::vector<uint8_t>{'2'});
    uint8_t arc[18] = {1, 2, '+', '0', '1', '2', '3', '4', '5', ' ', 'g'};
    expectWeight(arc, 1235);
    arc[1] = 3;
    expectIgnored(arc); // Not a Felicita header.
    arc[1] = 2;
    arc[0] = 2;
    expectIgnored(arc);
    arc[0] = 1;
    arc[9] = 'o';
    arc[10] = 'z';
    assert(notify(arc).link == Link::Stale); // The digits are ounces now.
    arc[9] = ' ';
    arc[10] = 'g';
    expectWeight(arc, 1235);
    arc[2] = '-';
    arc[8] = '4';
    expectWeight(arc, -1234);
    expectIgnored({arc, 17});
    arc[5] = ':';
    expectIgnored(arc);
    arc[5] = '/';
    expectIgnored(arc);
    arc[5] = '2';
    arc[2] = '+';
    expectWeight(arc, 1234);
    arc[2] = '-';
    deliver(arc);
    arc[2] = '+';
    assert(notify(arc).low == -1234);
    client->service.weight.noResponseOnly = true;
    expectTare(client->service.weight, {0x54}, arc, 301);

    connectScale("Felicita Arc", "FFE0", "FFE1");
    expectWeight(arc, 1234);
    auto &data = client->service.weight;
    data.responseOnly = true;
    data.lastWrite.clear();
    pollClient(true, 303);
    fake::step();
    assert(data.lastWrite.empty()); // Never fall back to a blocking write with response.
    assert(pollClient(true, 303).link == Link::Scanning);
    runUntil([] { return !client; });

    connectScale("Felicita Arc", "FFE0", "FFE1");
    expectWeight(arc, 1234);
    assert(pollClient(false).link == Link::Off);
    deliver(arc); // The callback can arrive before the worker observes disable.
    assert(pollClient(true).link == Link::Scanning);
    assert(pollClient(false).link == Link::Off);
    runUntil([] { return !client; });

    assign(static_cast<Driver>(255)); // An unknown driver from a newer configuration must not guess from the name.
    assert(pollClient(true).link == Link::Scanning);
    runUntil([] { return scan.isScanning(); });
    advertise("Felicita Arc", primary);
    fake::step();
    assert(!scan.isScanning() && !client);
    assert(pollClient(false).link == Link::Off);
    runUntil([] { return selectClientScale(std::nullopt); });
    assert(pollClient(true).link == Link::Scanning);
    fake::step();
    assert(!scan.isScanning() && !client);
    dualRadioContracts();
    fake::stop();
}
