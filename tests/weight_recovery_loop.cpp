#include "firmware/PanelModel.h"
#include "Log.h"
#include "ble/Ble.h"
#include "ble/ScaleClient.h"
#include "network/Lan.h"
#include "network/Network.h"
#include "ota/ReleaseService.h"
#include "storage/Diagnostics.h"
#include <NimBLEDevice.h>
#include <esp_timer.h>

// Only the peripheral BLE server, network and updater are out of scope here.
void queueBleLog(LogLine &) {}
void startBle(const uint8_t *) { scale::startClient(false); }
bool firmwareUpdate::loop(bool, bool, bool, bool) { return false; }
bool firmwareUpdate::canWriteNewShotSlots() { return true; }
bool firmwareUpdate::needsBleRadio() { return false; }
bool firmwareUpdate::bootConfirmed() { return true; }
void releaseService::setMachineReady(bool, bool, bool) {}
void releaseService::persist(bool, bool) {}
bool releaseService::directRestartAllowed() { return true; }
bool lan::identityCorrupt() { return false; }
void lan::persistIdentity() {}
void network::processSettings(bool) {}
bool network::settingsUnreadable() { return false; }
void network::setCommandBusy(bool, bool) {}
void network::pause(bool) {}
bool network::takeCommand(network::Command &) { return false; }
bool network::detailsRequested() { return false; }
void network::publishDetails(const homeAssistant::Details &) {}
bool network::setDisplayName(std::string_view) { return true; }
uint32_t takeProtocolRequest(protocol::Request &) { return 0; }
void publishProtocolReply(const protocol::Reply &) {}
void network::start(const char *, const char *) {}

void setup();
void loop();
extern MachineSettings machineSettings;
extern ShotHistory shotHistory;
extern PreferenceHelper preferenceHelper;

namespace
{
using NimBLEDevice::client;
using NimBLEDevice::scan;
constexpr NimBLEAddress assigned{{0x63, 0xa1, 0x4e, 0x03, 0xaa, 0xf1}, 1};
constexpr NimBLEAddress other{{0x63, 0xa1, 0x4e, 0x03, 0xaa, 0xf2}, 1};
constexpr int pump = 5;

void stepUntil(auto done)
{
    for (unsigned steps = 0; !done(); ++steps)
    {
        require(steps < 100, "radio worker did not reach the expected state");
        fake::step();
    }
}

void advertise(NimBLEAddress address)
{
    NimBLEAdvertisedDevice device{"BOOKOO_SC", true, address};
    scan.callbacks->onResult(&device);
}

void connect()
{
    stepUntil([] { return scan.isScanning(); });
    advertise(other);
    fake::step();
    require(!client && scan.isScanning(), "a namesake cannot replace the assigned scale");
    NimBLEDevice::nextClient.service = {"0FFE", "FF11", "FF12", {}, {}};
    advertise(assigned);
    stepUntil([] { return client && client->service.weight.notify; });
    require(client->address == assigned, "connect to the stored identity");
}

void notify(int tenths)
{
    const unsigned hundredths = unsigned(tenths < 0 ? -tenths : tenths) * 10;
    uint8_t bytes[20] = {3, 0x0b, 0, 0, 0, 0, uint8_t(tenths < 0 ? '-' : '+'),
                         uint8_t(hundredths >> 16), uint8_t(hundredths >> 8), uint8_t(hundredths)};
    for (unsigned i = 0; i < 19; ++i) bytes[19] ^= bytes[i];
    auto &weight = client->service.weight;
    weight.notify(&weight, bytes, sizeof(bytes), true);
}

void report(int tenths)
{
    notify(tenths);
    loop();
}

void key(int group, unsigned button, bool down, int scans = 3)
{
    panelKeys[group - 1][button] = down;
    while (scans--) loop();
}

int valve(int group) { return group == 1 ? 4 : 2; }

void startTare(int group, unsigned button)
{
    report(1200);
    key(group, button, true, 20);
    key(group, button, false);
    require(!testPins[valve(group)], "the physical key cannot open water before zero");
    auto &command = client->service.command;
    command.lastWrite.clear();
    stepUntil([&] { return !command.lastWrite.empty(); });
    require(command.lastWrite == std::vector<uint8_t>{0x03, 0x0a, 0x01, 0, 0, 0x08}, "driver writes the physical tare");
    command.lastWrite.clear();
}

void pour(int group, unsigned button = 0)
{
    startTare(group, button);
    for (int i = 0; i < 12; ++i) report(0);
    require(testPins[valve(group)] && testPins[pump], "fresh zero opens the valve and pump");
}

void expectNoTare()
{
    // Give the worker a chance to send a command before checking the radio.
    fake::step();
    fake::step();
    require(client && client->service.command.lastWrite.empty(), "recovery never writes another tare");
}

auto newest() { return shots::newest(shotHistory.entries()); }

void expectShot(unsigned previous, shots::Outcome outcome, int weight)
{
    require(newest() == previous + 1, "publish exactly one finished shot, with no settling delay");
    const auto &last = shotHistory.entries().records[newest() % shots::capacity];
    require(last.outcome == uint8_t(outcome) && last.weight == weight && last.targetTenths == 100,
            "history preserves the closing evidence and original target");
}

void recoveredCutoff(int group)
{
    const auto previous = newest();
    testMillis = UINT32_MAX - 2000;
    pour(group);
    notify(160); // Queued just before losing the old stream.
    client->disconnect();
    require(testPins[valve(group)] && testPins[pump], "losing an open ordinary shot does not cut water asynchronously");
    loop();
    testMillis += 2100;
    testTimerEpochMs += int64_t{1} << 32;
    loop();
    require(testPins[valve(group)] && testPins[pump], "offline water survives two seconds and clock rollover");
    connect();
    report(98);
    expectNoTare();

    client->disconnect();
    loop();
    testMillis += 91000;
    loop();
    require(testPins[valve(group)] && testPins[pump] && newest() == previous, "a second outage survives 90 seconds");
    connect();
    notify(160);
    testMillis += scale::staleAfterMs;
    report(98);
    require(testPins[valve(group)], "a stale high followed by a fresh low on the same poll cannot stop the pour");
    expectNoTare();

    const int manual = 3 - group;
    if constexpr (panelGroups == 2)
    {
        key(manual, stopKey, true, 20);
        key(manual, stopKey, false);
        require(testPins[valve(manual)], "second group starts manual Continuous without taking the scale");
        testGpioChangeHook = [] { require(testPins[pump], "recovered cutoff must not interrupt shared pump demand"); };
    }
    report(100);
    testGpioChangeHook = nullptr;
    require(!testPins[valve(group)], "recovered target closes only the weight valve");
    expectShot(previous, shots::Outcome::Target, 100);
    if constexpr (panelGroups == 2)
    {
        require(testPins[valve(manual)] && testPins[pump], "manual water survives the cutoff");
        key(manual, stopKey, true);
        key(manual, stopKey, false);
    }
    require(!testPins[pump], "pump stops after the last water demand ends");
}

void overflowingAndInterrupted(int group)
{
    const auto previous = newest();
    pour(group);
    testMillis += shots::minimumMs;
    report(98);
    for (size_t i = 0; i <= capacity; ++i) notify(160);
    loop();
    require(testPins[valve(group)] && newest() == previous, "overflow discards all queued high readings");
    report(98);
    expectNoTare();
    require(testPins[valve(group)], "fresh low after overflow cannot reuse a discarded high");
    report(100);
    expectShot(previous, shots::Outcome::Target, 100);

    pour(group);
    const auto beforeGap = newest();
    // Reach the history duration without an earlier gap so only this poll can mark it interrupted.
    for (unsigned elapsed = 0; elapsed < shots::minimumMs; elapsed += 500)
    {
        testMillis += 500;
        report(98);
    }
    testMillis += scale::staleAfterMs;
    report(130); // Ready and interrupted on the same poll, with no intervening stale pass.
    require(!testPins[valve(group)] && !testPins[pump], "first fresh value closes even when it reports a gap");
    expectShot(beforeGap, shots::Outcome::Target, 130);
    expectNoTare();
}

void ordinaryStops(int group)
{
    pour(group);
    const auto previous = newest();
    testMillis += shots::minimumMs;
    report(-20);
    require(testPins[valve(group)], "exactly -2 g remains inside the allowed range");
    report(-21);
    require(!testPins[valve(group)] && !testPins[pump], "negative weight closes the ordinary shot on that pass");
    const auto &log = diagnostics::journal.entries();
    require(log.events[log.size - 1].code == diagnostics::Code::ScaleCupRemoved, "cup removal records a warning");
    expectShot(previous, shots::Outcome::Aborted, -21);

    pour(group);
    const auto beforeStop = newest();
    testMillis += shots::minimumMs;
    client->disconnect();
    loop();
    connect();
    key(group, stopKey, true, 2);
    require(testPins[valve(group)], "STOP is not debounced yet");
    report(160);
    require(!testPins[valve(group)] && !testPins[pump] && newest() == beforeStop + 1 &&
            shotHistory.entries().records[newest() % shots::capacity].outcome == uint8_t(shots::Outcome::Stopped),
            "physical STOP beats the cutoff notification on the same pass");
    key(group, stopKey, false);
    report(130);
    expectNoTare();
    require(!testPins[valve(group)] && newest() == beforeStop + 1, "late notifications cannot restart or revise the shot");
}

void disconnectBeforeOpening(unsigned button)
{
    using namespace diagnostics;
    const auto &log = journal.entries();
    const auto before = log.totals[unsigned(Code::ScaleAborted)].count;
    const auto previous = newest();
    startTare(1, button);
    report(0);
    testMillis += 110;
    testDigitalReadHook = [](int pin) {
        require(!testPins[valve(1)], "disconnect between the final zero poll and relay application");
        client->disconnect();
        testDigitalReadHook = readPanelPin;
        return readPanelPin(pin);
    };
    report(0);
    require(!testPins[valve(1)] && !testPins[pump] && !machineSettings.scale.anyActive() && newest() == previous,
            "only a pour that already opened may survive a disconnect");
    stepUntil([] { return !client; });
    loop();
    require(log.totals[unsigned(Code::ScaleAborted)].count == before + 1 && log.size,
            "a late disconnect records exactly one scale abort");
    const auto &event = log.events[log.size - 1];
    require(event.code == Code::ScaleAborted && event.severity == Severity::Error && event.context == 1 &&
                event.measurement == int32_t(ScaleAbort::LinkLost), "record the group and link failure");
}

void lostLearningCup(int group, unsigned button)
{
    auto &control = machineSettings.scale;
    pour(group, button);
    report(-30);
    require(!testPins[valve(group)] && !testPins[pump], "learning and calibration cut water on the next pass");
    require(!control.anyActive(), "a failed learning workflow releases its reservation");
}
}

int main() try
{
    testDigitalReadHook = readPanelPin;
    require(preferenceHelper.writeScaleIdentity({assigned.bytes, assigned.type, scale::Driver::Bookoo}), "persist scale assignment");
    setup();
    auto &control = machineSettings.scale;
    auto &dose = machineSettings.dose;
    require(dose.setMode(DoseMode::BrewByWeight, false) == CommandResult::Ok &&
            dose.setTarget(Preset(0), DoseMode::BrewByWeight, 100, false) == CommandResult::Ok, "enable the ordinary weight dose");
    loop(); // Hand off the stored assignment while radio polling is disabled.
    loop();
    connect();
    disconnectBeforeOpening(0);
    connect();
    for (int group : activeGroups)
    {
        startTare(group, 0);
        report(0);
        notify(-21);
        report(0);
        require(!testPins[valve(group)] && !testPins[pump] && !control.anyActive(),
                "cup removal after tare prevents opening even if a new zero is queued");
        recoveredCutoff(group);
        overflowingAndInterrupted(group);
        ordinaryStops(group);
    }
    require(dose.setMode(DoseMode::Volumetric, false) == CommandResult::Ok, "switch to volumetric learning");
    dose.teach(scale::Program::Open, 0, false);
    dose.teach(scale::Program::Armed, 180, false);
    disconnectBeforeOpening(0);
    require(control.teachingState() == scale::Program::Failed, "a late disconnect fails learning");
    require(control.calibrate(1, 1) == CommandResult::Ok, "arm calibration before disconnect");
    loop();
    connect();
    disconnectBeforeOpening(stopKey);
    require(control.calibrationState() == doses::Calibration::Failed, "a late disconnect fails calibration");
    dose.teach(scale::Program::Open, 0, false);
    dose.teach(scale::Program::Armed, 180, false);
    loop();
    connect();
    lostLearningCup(activeGroups.front(), 0);
    require(control.calibrate(1, activeGroups.front()) == CommandResult::Ok, "arm flow calibration");
    lostLearningCup(activeGroups.front(), stopKey);
    client->disconnect();
    stepUntil([] { return !client; });
    fake::stop();
}
catch (const std::exception &error)
{
    std::fprintf(stderr, "Weight recovery: %s\n", error.what());
    if (fake::taskCount) fake::stop();
    return 1;
}
