#include "ble/ScaleClient.h"
#include <NimBLEDevice.h>
#include <cassert>
#include <span>

using NimBLEDevice::client;
using NimBLEDevice::scan;
using scale::Link;
using scale::pollClient;

void scale::invalidateScale() { ++Sample::generation; }

static void runUntil(auto done)
{
    for (int steps = 0; !done(); ++steps)
    {
        assert(steps < 1000);
        fake::step();
    }
}

static void connectScale(const char *name, const char *service, const char *weight, const char *command = "")
{
    assert(pollClient(true).link == Link::Scanning);
    runUntil([] { return scan.isScanning(); });
    {
        NimBLEAdvertisedDevice device{name};
        scan.callbacks->onResult(&device);
    }
    runUntil([] { return client && client->connecting; });
    // Only the main thread can release the stalled connect, after polling.
    for (int i = 0; i < 10; ++i)
        assert(pollClient(true).link == Link::Connecting);
    client->service = {service, weight, command, {}, {}};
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

static void deliver(std::span<uint8_t> packet)
{
    ++fake::now;
    auto &weight = client->service.weight;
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

int main()
{
    scale::startClient();
    assert(pollClient(false).link == Link::Off);
    pollClient(true);
    runUntil([] { return scan.isScanning(); });
    NimBLEAdvertisedDevice serial{""};
    scan.callbacks->onResult(&serial);
    fake::step();
    assert(scan.isScanning() && !client);

    uint8_t grams[] = {0xef, 0xdd, 8, 3, 90, 2, 5, 90};
    uint8_t ounces[] = {0xef, 0xdd, 8, 3, 90, 5, 8, 90};
    uint8_t weight[] = {0xef, 0xdd, 0x0c, 8, 5, 0xd2, 4, 0, 0, 1, 0, 0xdb, 9};
    uint8_t timer[] = {0xef, 0xdd, 0x0c, 12, 5, 0xd7, 4, 0, 0, 2, 2, 7, 1, 2, 3, 0xee, 15};
    connectScale("Lunar", "49535343-fe7d-4ae5-8fa9-9fafd205e455",
                 "49535343-1e4d-4bd9-ba61-23c647249616", "49535343-8841-43f4-a8d4-ecbe34729bb3");
    expectIgnored(weight);
    notify(grams);
    expectWeight(weight, 1234);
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
    uint8_t splitZero[] = {0xef, 0xdd, 0x0c, 8, 5, 0, 0, 0, 0, 1, 0, 9, 5};
    deliver({splitZero, 12});
    const auto beforeTare = pollClient(true, 102);
    fake::step();
    const auto partial = notify({splitZero + 12, 1}, 102);
    assert(partial.at == beforeTare.at && partial.tareId == 0);
    assert(notify(splitZero, 102).tareId == 102);
    expectWeight({timer + 3, 14}, -124);
    weight[5] ^= 1;
    expectIgnored({weight + 3, 10});
    expectIgnored({timer + 3, 10});
    disconnectScale();
    assert(notify(timer).link == Link::Scanning); // Before the worker runs cleanup.

    connectScale("BOOKOO_SC", "0FFE", "FF11", "FF12");
    uint8_t bookoo[20] = {3, 0x0b, 0, 0, 0, 0, '-', 1, 2, 3};
    bookoo[19] = 0x25;
    expectWeight(bookoo, -6605);
    expectIgnored({bookoo, 19});
    bookoo[19] ^= 1;
    expectIgnored(bookoo);
    bookoo[1] = 0x0a; // A system message with a valid checksum.
    expectIgnored(bookoo);
    uint8_t zero[20] = {3, 0x0b, 0, 0, 0, 0, '+'};
    zero[19] = 0x23;
    const auto authorized = notify(zero);
    uint8_t boundary[20] = {3, 0x0b, 0, 0, 0, 0, '-', 0, 0, 200};
    boundary[19] = 0xed;
    deliver(boundary);
    assert(authorized.current()); // Exactly -2 g is allowed.
    uint8_t removed[20] = {3, 0x0b, 0, 0, 0, 0, '-', 0, 0x27, 0x10};
    removed[19] = 0x12;
    deliver(removed);
    assert(!authorized.current()); // -100 g must revoke before another poll.
    deliver(zero);
    assert(!authorized.current() && pollClient(true).low == -1000);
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
    assert(notify(zero).link == Link::Stale);
    for (size_t i = 0; i <= capacity; ++i) deliver(zero);
    assert(pollClient(true).link == Link::Stale);
    expectWeight(zero, 0);
    const auto lastReport = millis();
    client->stallDisconnect = true;
    runUntil([] { return pollClient(true).link == Link::Scanning; });
    assert(millis() - lastReport >= 5000 && millis() - lastReport < 5100);
    runUntil([] { return scan.isScanning(); });
    assert(notify(cup).link == Link::Scanning); // Late notification on the retiring client.
    client->stallDisconnect = false;
    client->disconnect();
    scan.stop();
    runUntil([] { return !client; });

    connectScale("BOOKOO_SC", "0FFE", "FF11", "FF12");
    deliver(cup);
    client->disconnect();
    const auto lost = pollClient(true);
    assert(lost.link == Link::Scanning && lost.interrupted);
    assert(!pollClient(true).interrupted);

    connectScale("BOOKOO_SC", "0FFE", "FF11", "FF12");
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
    pollClient(true);
    client->service.command.lastWrite.clear();
    expectWeight(cup, 50);
    pollClient(true, 201);
    scale::cancelTare();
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
    connectScale("BOOKOO_SC", "0FFE", "FF11", "FF12");
    expectWeight(cup, 50);
    expectTare(client->service.command, {0x03, 0x0a, 0x01, 0, 0, 0x08}, cup, 201);

    connectScale("Felicita Arc", "FFE0", "FFE1");
    uint8_t arc[18] = {1, 2, '+', '0', '1', '2', '3', '4', '5', ' ', 'g'};
    expectWeight(arc, 1235);
    arc[1] = 3;
    expectIgnored(arc); // Not a Felicita header.
    arc[1] = 2;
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
    pollClient(true, 302);
    fake::step();
    assert(data.lastWrite.empty()); // Never fall back to a blocking write with response.
    assert(pollClient(true, 302).link == Link::Scanning);
    runUntil([] { return !client; });

    connectScale("Felicita Arc", "FFE0", "FFE1");
    expectWeight(arc, 1234);
    assert(pollClient(false).link == Link::Off);
    runUntil([] { return !client; });
    fake::stop();
}
