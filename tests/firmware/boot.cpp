#include "PanelModel.h"
#include "Scenarios.h"
#include "StateMachineFixture.h"
#include "Log.h"
#include "ble/Ble.h"
#include "network/Lan.h"
#include "network/LanCommands.h"
#include "network/HomeAssistantDetails.h"
#include "network/Network.h"
#include "ota/ReleaseService.h"
#include "protocol/Published.h"
#include "state/BoilerStateHandler.h"
#include "storage/Diagnostics.h"
#include <algorithm>
#include <cstring>
#include <esp_mac.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <esp_wifi.h>
#include <initializer_list>
#include <utility>

#ifdef TEST_OTA_MACHINE_LOOP
#include <Update.h>
#include <esp_http_client.h>
#endif

static std::string bleLine;
void queueBleLog(LogLine &line) { bleLine.assign(line.bytes, line.length); }
static bool bleStarted = false;
static bool networkStarted = false;
static network::Command networkCommand{};
void network::start(const char *name, const char *factoryId)
{
    require(std::string(factoryId) == "12A004BC00FE" &&
                std::string(name) == (GROUP_TWO_ACTIVE ? "BrewPilot-M29-12A004BC00FE" : "BrewPilot-S27-12A004BC00FE"),
            "the network identifies this machine by model and factory ID");
    require(!bleStarted, "the network must exist before Bluetooth asks for its characteristics");
    networkStarted = true;
}
void startBle(const uint8_t mac[6])
{
    require(networkStarted && mac[0] == 0x12 && mac[5] == 0xFE, "BLE follows the network and receives the factory MAC");
    require(testLoopWdtEnabled && (!FLOWMETERS_ACTIVE || (testInterrupts[16].callback &&
                (!GROUP_TWO_ACTIVE || testInterrupts[35].callback))),
            "BLE startup must follow watchdog and flow interrupt admission");
    require(testPins[4] == outputOff && testPins[5] == outputOff && testPins[15] == outputOff &&
                testPins[18] == outputOff && (!GROUP_TWO_ACTIVE || testPins[2] == outputOff),
            "BLE startup must leave all installed relays inactive");
    bleStarted = true;
}
static protocol::Request machineRequest;
static protocol::Reply machineReply;
uint32_t takeProtocolRequest(protocol::Request &request)
{
    request = std::exchange(machineRequest, protocol::Request{});
    return protocol::token(request);
}
void publishProtocolReply(const protocol::Reply &reply) { machineReply = reply; }
#ifndef TEST_OTA_MACHINE_LOOP
using protocol::Operation;
using protocol::Result;

static protocol::Request commandFrame(Operation operation, std::initializer_list<uint8_t> bytes = {})
{
    static uint32_t id = 0;
    protocol::Request request{{protocol::version, uint8_t(operation), 41}, protocol::headerSize + bytes.size()};
    auto *out = request.bytes.data() + 6;
    bytes::put(out, ++id);
    std::copy(bytes.begin(), bytes.end(), out);
    return request;
}

static void teach(uint8_t command, uint16_t weight = 0)
{
    machineRequest = commandFrame(Operation::Teach, {command, uint8_t(weight), uint8_t(weight >> 8)});
}

static void calibrate(uint8_t command, int group)
{
    machineRequest = commandFrame(Operation::Calibrate, {command, uint8_t(group)});
}

static protocol::Request doseTargets(const DoseControl &dose, DoseValues targets)
{
    auto request = commandFrame(Operation::SetTargets);
    auto *out = request.bytes.data() + protocol::headerSize;
    bytes::put(out, uint32_t(41) ^ dose.editRevision());
    for (auto target : targets) bytes::put(out, target);
    request.size += 20;
    return request;
}

static Result commandResult() { return Result(machineReply.bytes[protocol::headerSize]); }
#endif
static bool networkPaused = false;
static bool scaleWanted = false;
#ifndef TEST_OTA_MACHINE_LOOP
static bool updating = false;
static bool bleUpdate = true;
static bool updatePolled = false;
static bool updateReady = false;
static bool shotSlotsWritable = true;
static uint32_t updateWorkMs = 0;
bool firmwareUpdate::loop(bool settled, bool, bool, bool)
{
    updatePolled = true;
    updateReady = settled;
    testMillis += updateWorkMs;
    return updating;
}
bool firmwareUpdate::canWriteNewShotSlots() { return shotSlotsWritable; }
bool firmwareUpdate::needsBleRadio() { return updating && bleUpdate; }
bool firmwareUpdate::bootConfirmed() { return true; }
#endif
void network::processSettings(bool) {}
void releaseService::setMachineReady(bool, bool, bool) {}
void releaseService::persist(bool, bool) {}
bool releaseService::directRestartAllowed() { return true; }
static bool networkFault;
bool network::settingsUnreadable() { return networkFault; }
static bool lanFault;
static bool lanIdentityPending;
bool lan::identityCorrupt() { return lanFault; }
void lan::persistIdentity() { lanIdentityPending = false; }
static bool commandsBusy;
static bool dosesBusy;
static bool busyAtDequeue;
void network::setCommandBusy(bool busy, bool programming)
{
    commandsBusy = busy;
    dosesBusy = busy || programming;
}
void network::pause(bool paused) { networkPaused = paused; }
static bool sampleDetails;
static homeAssistant::Details details;
bool network::detailsRequested() { return std::exchange(sampleDetails, false); }
void network::publishDetails(const homeAssistant::Details &snapshot) { details = snapshot; }
bool network::setDisplayName(std::string_view name) { return PreferenceHelper::writeMachineName(name); }
bool network::takeCommand(network::Command &command)
{
    busyAtDequeue = commandsBusy;
    command = std::exchange(networkCommand, network::Command{});
    return command.kind != network::Command::Kind::None;
}
static scale::Sample scaleSample{};
static uint32_t requestedTare = 0;
static std::optional<scale::Identity> radioIdentity;
static std::optional<scale::Identity> secondRadioIdentity;
static scale::Sample secondScaleSample{};
static bool secondScaleWanted;
static uint32_t secondRequestedTare;
static unsigned scaleClosingPolls = 0;
bool scale::selectClientScales(std::optional<Identity> identity, std::optional<Identity> second)
{
    require(!scaleWanted && !secondScaleWanted, "selection is only handed off after polling disabled");
    if (scaleClosingPolls)
    {
        --scaleClosingPolls;
        return false;
    }
    radioIdentity = identity;
    secondRadioIdentity = second;
    scaleSample = {Link::Scanning, 0, 0};
    secondScaleSample = {Link::Scanning, 0, 0};
    return true;
}
void scale::cancelTare(ClientSlot) {}
bool scaleSearching = false;
scale::SearchResults scaleResults;
void scale::searchClient(bool enabled) { scaleSearching = enabled; }
scale::SearchResults scale::searchResults() { return scaleResults; }
scale::Sample scale::pollClient(ClientSlot slot, bool enabled, uint32_t tare)
{
    const bool primary = slot == ClientSlot::Primary;
    if (testScaleReading)
    {
        if (!primary) return {Link::Off, 0, 0};
        scaleSample = *testScaleReading; // The final opening poll sees the same reading until a new one arrives.
        return scaleSample;
    }
    (primary ? scaleWanted : secondScaleWanted) = enabled;
    (primary ? requestedTare : secondRequestedTare) = tare;
    return enabled ? (primary ? scaleSample : secondScaleSample) : scale::Sample{Link::Off, 0, 0};
}
[[maybe_unused]] static Published published()
{
    Published snapshot;
    latestSnapshot(snapshot);
    return snapshot;
}

// Firmware entry points and globals from src/main.cpp.
extern State state;
extern StateHandler stateHandler;
extern MachineSettings machineSettings;
extern ShotHistory shotHistory;
void setup();
void loop();

#ifndef TEST_OTA_MACHINE_LOOP
namespace
{
bool matches(const std::optional<scale::Identity> &observed, const scale::Identity &expected)
{
    return observed && observed->address == expected.address && observed->addressType == expected.addressType &&
           observed->driver == expected.driver;
}

bool storedDoses(unsigned a, unsigned b, unsigned c, unsigned d)
{
    return testStoredDose(0) == a && testStoredDose(1) == b && testStoredDose(2) == c && testStoredDose(3) == d;
}

// Runs one loop pass for each Home Assistant command.
void sendCommands(std::initializer_list<network::Command> commands)
{
    for (const auto &command : commands)
    {
        networkCommand = command;
        loop();
    }
}

void homeAssistantDetails(PreferenceHelper &store)
{
    auto &counters = stateHandler.usageCounters();
    auto &control = machineSettings.scale;
    using diagnostics::Code;
    using diagnostics::journal;
    const auto command = [](const char *key, const char *value = "PRESS") {
        networkCommand = homeAssistant::detailsCommand(key, value);
        require(networkCommand.kind != network::Command::Kind::None, "the HA adapter must parse the advertised command");
        sampleDetails = true;
        loop();
        require(!state.groupValveOpen() && !state.outputs().pump(), "HA maintenance and arming commands must leave outputs off");
    };
    const auto refused = [](const char *reason) { return Serial.lastLine.find(reason) != std::string::npos; };
    counters.backflush(1);
    counters.extraction(1, 0, false, 5000);
    counters.extraction(1, 1, true, 5000);
    const auto fillTotal = counters.values().machine[size_t(usage::Machine::Fills)];
    command("cleaning_reminder_every", "1");
    require(details.cleaning.reminder[0] && details.cleaning.sinceCleaning[0] == 2,
            "cleaning settings affect the live reminder, without clearing its independent count");
    command("reset_usage_group1_left_single");
    require(details.usage.groups[0][0] == 0 && details.usage.groups[0][1] != 0 &&
            details.usage.groups[0][size_t(usage::Group::Extractions)] >= 2,
            "resetting one dose does not reset another dose or the parent extraction total");
    command("reset_usage_group1");
    require(details.usage.groups[0] == decltype(details.usage.groups)::value_type{} &&
            details.usage.machine[size_t(usage::Machine::Fills)] == fillTotal && details.cleaning.reminder[0],
            "a group usage reset leaves machine totals and cleaning alone");
    command("reset_usage_uptime_ms");
    require(!details.usage.machine[size_t(usage::Machine::UptimeMs)], "machine counters can be reset separately");
    command("reset_usage");
    require(details.usage.machine == decltype(details.usage.machine){} && details.cleaning.sinceCleaning[0] == 2,
            "reset all usage preserves the cleaning reminder");
    command("reset_group1_cleaning");
    loop();
    usage::Counters reloaded;
    reloaded.load(store);
    require(!details.cleaning.reminder[0] && !reloaded.values().sinceCleaning[0], "cleaning reset persists on the next idle pass");

    journal.condition(Code::BoilerFill, 0, true);
    command("clear_diagnostics");
    require(!details.diagnostics.size && !details.diagnostics.totals[unsigned(Code::NoFlow)].count,
            "diagnostic clear removes the event ring and aggregates");

    auto &dose = machineSettings.dose;
    const auto oldTargets = dose.settings().targets;
    command("tea_ms", "731");
    require(details.teaMs == 731 && testStorage.at("T_M") == 731, "HA stores a duration without opening the water valve");
    std::string storedName;
    using Read = PreferenceHelper::Read;
    require(PreferenceHelper::readMachineName(storedName) == Read::Missing && storedName.empty(),
            "missing machine name leaves the factory label alone");
    testStorage["MACHINE_NAME"] = 0;
    testBlobs["MACHINE_NAME"].clear();
    require(PreferenceHelper::readMachineName(storedName) == Read::Unreadable && storedName.empty(),
            "an empty blob is corrupt, unlike a missing name or a stored factory-name reset");
    testStorage["MACHINE_NAME"] = 33;
    testBlobs["MACHINE_NAME"] = std::string(33, 'a');
    PreferenceHelper::readMachineName(storedName);
    require(storedName.empty(), "unterminated machine name is rejected");
    testBlobs["MACHINE_NAME"].back() = '\0';
    testBlobs["MACHINE_NAME"].front() = '\n';
    PreferenceHelper::readMachineName(storedName);
    require(storedName.empty() && !PreferenceHelper::writeMachineName("bad\nname"), "invalid machine names are rejected on read and write");
    testFailOpen = true;
    require(PreferenceHelper::readMachineName(storedName) == Read::Unavailable && storedName.empty() &&
                !PreferenceHelper::writeMachineName("Unavailable"), "machine names fail safely when NVS cannot open");
    testFailOpen = false;
    command("machine_name", "Bar Café");
    PreferenceHelper::readMachineName(storedName);
    require(storedName == "Bar Café", "renaming persists through a fresh NVS handle");
    testFailReadKey = "MACHINE_NAME";
    require(PreferenceHelper::readMachineName(storedName) == Read::Unavailable && storedName.empty() &&
                !PreferenceHelper::writeMachineName("Not saved"), "a key access failure cannot clobber a saved name");
    testFailReadKey.clear();
    testFailWriteKey = "MACHINE_NAME";
    command("machine_name", "Not saved");
    testFailWriteKey.clear();
    require(refused("Machine name refused: storage error"), "a setting that was not saved says so in the log");
    PreferenceHelper::readMachineName(storedName);
    require(storedName == "Bar Café", "a failed rename leaves the persisted name alone");
    command("machine_name", "");
    PreferenceHelper::readMachineName(storedName);
    require(storedName.empty(), "empty input restores the factory display name on reboot");
    command("timed_right_double", "27435");
    require(refused("Timed target refused: not possible now"), "a target for an inactive mode says so in the log");
    require(details.doses.targets == oldTargets, "an inactive Timed entity cannot change volumetric targets");
    command("name_right_double", "Café");
    require(std::string_view(details.doses.names[3].data()) == "Café" && details.doses.targets == oldTargets,
            "naming a dose must not rescale its target");
    command("scale_assignment", "F6:05:04:03:02:01/1/2");
    constexpr scale::Identity expected{{1, 2, 3, 4, 5, 0xf6}, 1, scale::Driver::Felicita};
    require(matches(details.scale, expected), "HA assigns the exact address, type, and driver");
    if constexpr (groupCount == 2)
    {
        command("secondary_scale_assignment", "15:14:13:12:11:10/0/1");
        constexpr scale::Identity second{{0x10, 0x11, 0x12, 0x13, 0x14, 0x15}, 0, scale::Driver::Bookoo};
        require(matches(details.scale, expected) && matches(details.secondaryScale, second),
                "assigning group two preserves group one's peer");
        command("scale_assignment", "16:05:04:03:02:01/1/2");
        auto replacement = expected;
        replacement.address.back() = 0x16;
        command("secondary_scale_assignment", "16:05:04:03:02:01/1/1");
        scale::Identity saved{};
        std::optional<scale::Identity> savedSecond;
        require(store.readScaleIdentity(saved, savedSecond) == PreferenceHelper::Read::Loaded && saved == replacement &&
                matches(savedSecond, second), "primary edits preserve the secondary and the same peer cannot occupy both slots");
    }
    command("program_weight", "26.4");
    require(details.program == scale::Program::Armed, "HA arms pulse learning without starting water");
    scaleSample = {scale::Link::Ready, -13, millis()};
    secondScaleSample = {scale::Link::Ready, 387, millis()};
    sampleDetails = true;
    loop();
    require(details.groupScales[0].link == scale::Link::Ready && details.groupScales[0].tenths == -13,
            "group one reads its scale");
    if constexpr (groupCount == 2)
        require(details.groupScales[1].link == scale::Link::Ready && details.groupScales[1].tenths == 387,
                "group two reads its distinct scale");
    command("cancel_arm");
    require(details.program == scale::Program::Idle, "HA can cancel an armed weight program");
    if constexpr (groupCount == 2)
        command("calibrate_group2");
    else
        command("calibrate_group1");
    require(details.calibration == doses::Calibration::Armed && details.calibrationGroup == activeGroups.back(),
            "calibration reports its physical group and still waits for a physical press");
    command("program_weight", "26.4");
    require(refused("Program by weight refused: machine busy"), "a command that meets a session says so in the log");
    require(control.calibrationState() == doses::Calibration::Armed, "arming cannot take over calibration");
    command("cancel_arm");
    require(details.calibration == doses::Calibration::Idle, "HA can cancel armed calibration");
    calibrate(0, activeGroups.back());
    loop();
    if constexpr (groupCount == 2)
    {
        command("secondary_scale_assignment", "");
        require(details.scale && details.scale->address.back() == 0x16 && !details.secondaryScale,
                "clearing the second assignment keeps the current primary");
    }
    const auto stale = std::to_string(dose.editRevision());
    require(machineSettings.dose.setTarget(Preset(0), DoseMode::Volumetric, 849, false) == CommandResult::Ok, "a keypad edit changes the dose revision");
    const auto bytesBefore = testBlobs.at("DOSE_CFG");
    networkCommand = {network::Command::Kind(255), 0, 97};
    loop();
    require(testBlobs.at("DOSE_CFG") == bytesBefore && refused("Unknown command refused"),
            "an unrecognized command never writes a dose");
    command("confirm_mode_timed", stale.c_str());
    require(refused("Dose mode refused: confirmation outdated"), "an outdated confirmation says so in the log");
    require(details.doses.mode == DoseMode::Volumetric && details.doses.targets[0] == 849,
            "a stale HA confirmation cannot clear the changed targets");
    const auto current = std::to_string(dose.editRevision());
    const auto appRevision = std::to_string(uint32_t(41) ^ dose.editRevision());
    command("confirm_mode_timed", appRevision.c_str());
    require(details.doses.mode == DoseMode::Volumetric && testBlobs.at("DOSE_CFG") == bytesBefore,
            "an app session revision is not MQTT freshness");
    command("confirm_mode_timed", current.c_str());
    require(details.doses.mode == DoseMode::Timed && details.doses.targets == DoseValues{} &&
            std::string_view(details.doses.names[3].data()) == "Café", "fresh confirmation clears only targets");
    command("timed_right_double", "27435");
    require(details.doses.targets == DoseValues{0, 0, 0, 27435}, "HA edits only the selected duration in Timed mode");
    command("clear_target_right_double", current.c_str());
    require(details.doses.targets[3] == 27435, "an old revision cannot clear a newly edited target");
    command("timed_left_single", "6312");
    const auto edited = std::to_string(dose.editRevision());
    command("clear_target_right_double", edited.c_str());
    require(details.doses.targets == DoseValues{6312, 0, 0, 0}, "fresh confirmation clears only the selected slot");
    command("cancel_arm");
    require(control.program(scale::Program::Open, 0) == CommandResult::Ok, "the local user can open the weight program");
    command("cancel_arm");
    require(details.program == scale::Program::Idle, "HA can cancel an open program before it arms");
    command("program_weight", "26.4");
    require(details.program == scale::Program::Armed, "HA arms Timed learning without starting water");
    teach(0);
    loop();
    const auto timedRevision = std::to_string(dose.editRevision());
    command("confirm_mode_weight", timedRevision.c_str());
    command("program_weight", "26.4");
    require(details.doses.mode == DoseMode::BrewByWeight && details.program == scale::Program::Idle,
            "HA cannot arm weight learning in Brew by Weight mode");
    updating = true;
    sampleDetails = true;
    loop();
    require(details.groupScales[0].link == scale::Link::Off, "maintenance treats the scale radio as unavailable during OTA");
    updating = false;
    loop();
    const auto weightRevision = std::to_string(dose.editRevision());
    command("confirm_mode_timed", weightRevision.c_str());
    testFailOpen = true;
    dose.load();
    testFailOpen = false;
    command("program_weight", "26.4");
    require(details.program == scale::Program::Idle, "unavailable settings block arming");
}

// At scan zero the keypad first sees the disarm. BLE writes run after a scan,
// scale notifications before it. Exercise both orders through the real loop.
void calibrationTransitions()
{
    enum class End { Silence, Disconnect, Interrupted, Cancel, Expire };
    using Calibration = doses::Calibration;
    auto &control = machineSettings.scale;
    for (int group : activeGroups)
    for (auto end : {End::Silence, End::Disconnect, End::Interrupted, End::Cancel, End::Expire})
    for (int prior = end == End::Cancel ? 1 : 0; prior <= 2; ++prior)
    for (int contact = -2; contact <= 0; ++contact)
    for (unsigned bounce = 0; bounce < 8; ++bounce)
    {
        auto &key = panelKeys[group - 1][stopKey];
        const auto ready = [] { scaleSample = {scale::Link::Ready, 1250, millis()}; };
        uint32_t armedAt = 0;
        for (int scan = -3; scan < 0; ++scan)
        {
            if (scan == -prior - 1)
            {
                armedAt = testMillis;
                calibrate(1, group);
            }
            const bool cancel = scan == -1 && end == End::Cancel;
            if (cancel)
                calibrate(0, group);
            key = scan >= contact;
            ready();
            loop();
            if (scan >= -prior - 1)
                require(commandResult() == Result::Ok && published().activity.calibration == uint8_t(cancel ? Calibration::Idle : Calibration::Armed),
                        "BLE must acknowledge the expected calibration transition");
        }
        key = true;
        switch (end)
        {
        case End::Silence: testMillis = scaleSample.at + scale::staleAfterMs; break;
        case End::Disconnect: scaleSample = {scale::Link::Scanning, 0, millis()}; break;
        case End::Interrupted: ready(); scaleSample.interrupted = true; break;
        case End::Cancel: ready(); break;
        case End::Expire: testMillis = armedAt + scale::sessionTimeoutMs; ready(); break;
        }
        loop();
        require(published().activity.calibration == uint8_t(end == End::Cancel ? Calibration::Idle : Calibration::Failed) &&
                    !control.forGroup(group).tareRequest() && !state.groupValveOpen(), "disarm must precede an ordinary start");

        // Only three consecutive up samples span the 20 ms release debounce.
        for (int scan = 0; scan < 24; ++scan)
        {
            key = scan >= 3 || (bounce & (1u << scan));
            ready();
            loop();
            if (bounce || scan < 5)
                require(!state.groupValveOpen() && testPins[5] == outputOff, "a disarmed contact must not replay as Continuous");
            require(!control.forGroup(group).tareRequest(), "no Continuous press can tare after disarm");
        }
        require(!control.forGroup(group).activeGroup() && state.groupValveOpen() == (bounce == 0), "only a fresh press starts manual water");
        releasePanel();
        scaleSample = {scale::Link::Scanning, 0, millis()};
        for (int i = 0; i < 3; ++i)
            loop();
        if (!bounce)
        {
            require(state.groupValveOpen(), "losing the scale does not interrupt manual water");
            key = true;
            for (int i = 0; i < 3; ++i)
                loop();
            require(!state.groupValveOpen(), "a fresh Stop ends manual water");
            releasePanel();
            for (int i = 0; i < 3; ++i)
                loop();
        }
        require(!control.forGroup(group).activeGroup(), "disconnect must abort the control tare");
    }
}

// The eleventh 10 ms zero sample qualifies the tare. Cross every ordering of
// STOP, BLE cancel and scale loss one scan either side of that boundary.
void tareTransitions()
{
    enum class Zero { Clean, OldToken, Peak };
    constexpr int absent = 100;
    for (int group : activeGroups)
    for (auto zero : {Zero::Clean, Zero::OldToken, Zero::Peak})
    for (int stop : {9, 10, 11, absent})
    for (int cancel : {8, 9, 10, absent})
    for (int loss : {9, 10, 11, 22}) // Allow a new 100 ms zero interval in the control case.
    {
        auto &key = panelKeys[group - 1][stopKey];
        auto &control = machineSettings.scale;
        calibrate(1, group);
        scaleSample = {scale::Link::Ready, 1250, millis()};
        loop();
        key = true;
        for (int i = 0; i < 20; ++i)
            loop();
        const auto tare = control.forGroup(group).tareRequest();
        require(tare && control.forGroup(group).calibrating() && !state.groupValveOpen(), "armed contact must enter calibration tare");
        TareOracle model;
        for (int scan = 0; scan < 32; ++scan)
        {
            key = scan >= stop - 2;
            if (scan == cancel)
                calibrate(0, group);
            scaleSample = {scan == loss ? scale::Link::Scanning : scale::Link::Ready,
                           scan > loss ? 1250 : 0, millis(), tare};
            if (scan == 9 && zero == Zero::OldToken)
                scaleSample.tareId = tare - 1;
            if (scan == 9 && zero == Zero::Peak)
                scaleSample.high = scale::zeroTenths + 1; // A nonzero notification before zero in the same poll.
            model.advance(key, scan == cancel, scaleSample, tare);
            loop();
            const bool water = model.water;
            require(testPins[4] == (water && group == 1 ? outputOn : outputOff) &&
                        testPins[2] == (water && group == 2 ? outputOn : outputOff) &&
                        testPins[5] == (water ? outputOn : outputOff), "water must follow the earliest stop boundary");
            require(control.forGroup(group).activeGroup() == (model.active ? group : 0), "a pending STOP must not restart a tare");
        }
        releasePanel();
        for (int i = 0; i < 3; ++i)
            loop();
    }
}

// Drive raw panel contacts, the simulated scale driver and real firmware loop together.
struct ScaleRig
{
    const int group;
    const int valve = group == 1 ? 4 : 2;
    ScaleControl &control = machineSettings.scale;

    void report(int tenths, uint32_t token = 0, bool gap = false)
    {
        scaleSample = {scale::Link::Ready, tenths, millis(), token};
        scaleSample.interrupted = gap;
        loop();
    }

    void key(unsigned button, bool down, int scans = 3)
    {
        panelKeys[group - 1][button] = down;
        while (scans--) loop();
    }

    uint32_t tare(unsigned button)
    {
        report(1250);
        key(button, true, 20);
        key(button, false);
        require(control.forGroup(group).tareRequest() && requestedTare == control.forGroup(group).tareRequest() && !testPins[valve],
                "the physical key asks the driver to tare, with its valve closed");
        return requestedTare;
    }

    uint32_t pour(unsigned button)
    {
        const auto token = tare(button);
        for (int i = 0; i < 11; ++i)
            report(0, token);
        require(testPins[valve] && testPins[5], "fresh same-session zero opens water");
        return token;
    }

    void lose()
    {
        scaleSample = {scale::Link::Scanning, 0, 0};
        loop();
    }
};

void weightRecovery()
{
    using diagnostics::Code;
    using diagnostics::journal;
    using Outcome = shots::Outcome;
    for (int group : activeGroups)
    {
        ScaleRig rig{group};
        const auto seq = [] { return shots::newest(shotHistory.entries()); };
        const auto last = [&] { return shotHistory.entries().records[seq() % shots::capacity]; };
        rig.lose();
        const auto beforeTare = seq();
        rig.key(0, true);
        rig.key(0, false);
        require(!rig.control.forGroup(rig.group).activeGroup() && !testPins[5], "unready scale cannot start water");
        auto token = rig.tare(0);
        for (int i = 0; i < 12; ++i)
            rig.report(0, token - 1);
        require(!testPins[5], "old tare token cannot release water");
        rig.key(stopKey, true);
        rig.key(stopKey, false);
        require(!rig.control.forGroup(rig.group).activeGroup() && seq() == beforeTare, "STOP during tare records no shot");

        token = rig.tare(0);
        rig.report(0, token);
        testMillis += 100;
        rig.report(0, token, true);
        require(!rig.control.forGroup(rig.group).activeGroup() && !testPins[5], "new connection cannot complete the previous tare");

        using diagnostics::ScaleAbort;
        const auto rejectOpening = [&](ScaleAbort cause, void (*change)()) {
            token = rig.tare(0);
            rig.report(0, token);
            testMillis += 100;
            static void (*duringScan)();
            duringScan = change;
            testDigitalReadHook = [](int pin) {
                testDigitalReadHook = readPanelPin;
                duringScan();
                return readPanelPin(pin);
            };
            const auto &log = journal.entries();
            const auto before = log.totals[unsigned(Code::ScaleAborted)].count;
            rig.report(0, token);
            require(!rig.control.anyActive() && !testPins[5] && seq() == beforeTare,
                    "a lost zero at relay application cancels the dose without recording a shot");
            require(log.totals[unsigned(Code::ScaleAborted)].count == before + 1 && log.size,
                    "record one error at the opening boundary");
            const auto &event = log.events[log.size - 1];
            require(event.code == Code::ScaleAborted && event.context == group && event.measurement == int32_t(cause),
                    "report the affected group and the reason water stayed off");
        };
        rejectOpening(ScaleAbort::LinkLost, [] { scaleSample.at -= scale::staleAfterMs; });
        rejectOpening(ScaleAbort::LinkLost, [] { scaleSample.interrupted = true; });
        rejectOpening(ScaleAbort::TareChanged, [] { --scaleSample.tareId; });
        rejectOpening(ScaleAbort::CupRemoved, [] { scaleSample.low = scale::minimumTenths - 1; });
        rejectOpening(ScaleAbort::WaterInterlock, [] { scaleSample.high = scale::zeroTenths + 1; });
        rejectOpening(ScaleAbort::WaterInterlock, [] { scaleSample.low = -scale::zeroTenths - 1; });

        // Train a 1-tenth correction on group two as well. Group one's boot shot already trained it.
        if (group == 2)
        {
            token = rig.pour(0);
            rig.report(100, token);
            const auto observations = published().activity.groups;
            require(!rig.control.anyActive() && observations[1].phase == scale::Phase::Settling &&
                        observations[1].tenths == 100 && observations[0].phase == scale::Phase::Idle &&
                        observations[0].tenths == INT32_MIN,
                    "a shared scale publishes the drip only for the group that just closed");
            for (int i = 0; i < 3; ++i)
            {
                testMillis += 500;
                rig.report(101, token);
            }
        }
        for (int end : {98, 99, 151, -21})
        {
            const auto previous = seq();
            testMillis = UINT32_MAX - 2000;
            token = rig.pour(0);
            rig.report(98, token);
            require(testPins[rig.valve], "9.8 g is below the corrected 9.9 g cutoff");
            const auto warningCount = [&] { return journal.entries().totals[unsigned(Code::ScaleReadingLost)].count; };
            const auto warnings = warningCount();
            // An old high notification cannot cut water, even if it still has the right tare token.
            scaleSample = {scale::Link::Ready, 160, millis() - scale::staleAfterMs, token};
            loop();
            require(testPins[rig.valve] && warningCount() == warnings + 1, "stale data warns once and cannot stop the pour");
            testMillis += 2000;
            testTimerEpochMs += int64_t{1} << 32;
            loop();
            require(testPins[rig.valve] && testPins[5] && scaleWanted && !requestedTare && warningCount() == warnings + 1,
                    "an offline pour survives two seconds and clock rollover without another tare");
            rig.report(98); // First fresh, below cutoff, after a scale reboot with no tare token.
            rig.lose();
            testMillis += 91000;
            const bool boiler = end == 151;
            if (boiler) testProbe = 3000;
            loop();
            testMillis += 50;
            loop();
            require(testPins[rig.valve] && testPins[5] && scaleWanted && !requestedTare && warningCount() == warnings + 2,
                    "recurrent loss warns again and the pour survives 90 s");
            require(bool(testPins[18]) == boiler, "boiler demand is independent of scale recovery");
            rig.report(end);
            if (end == 98)
            {
                require(testPins[rig.valve] && seq() == previous, "below-cutoff recovery keeps dispensing");
                rig.report(-20);
                require(testPins[rig.valve], "exactly -2 g does not stop the pour");
                rig.report(99);
            }
            require(!testPins[rig.valve] && bool(testPins[5]) == boiler && seq() == previous + 1 && !requestedTare &&
                        last().targetTenths == 100 && last().correction == 1 &&
                        last().weight == (end == 98 ? 99 : end) &&
                        last().outcome == uint8_t(end == -21 ? Outcome::Aborted : Outcome::Target),
                    "the first qualifying fresh value closes water and records the outcome without settling");
            if (end == -21)
            {
                const auto &log = journal.entries();
                const auto &warning = log.events[log.size - 1];
                require(warning.code == Code::ScaleCupRemoved && warning.severity == diagnostics::Severity::Warning &&
                            warning.context == group, "a measured removed cup stops and warns");
            }
            for (int i = 0; i < 4; ++i)
            {
                testMillis += 500;
                rig.report(125);
            }
            require(!testPins[rig.valve] && seq() == previous + 1, "late weights cannot reopen or revise the shot");
            if (boiler)
            {
                testProbe = 0;
                for (int i = 0; i < 2; ++i)
                {
                    testMillis += 2100;
                    loop();
                    testMillis += 50;
                    loop();
                }
                require(!testPins[5], "the pump closes when the boiler releases its last demand");
            }
        }

        for (bool reconnectWithStop : {false, true})
        {
            const auto previous = seq();
            rig.pour(0);
            testMillis += shots::minimumMs;
            rig.lose();
            rig.key(stopKey, true, reconnectWithStop ? 2 : 3);
            if (reconnectWithStop)
            {
                require(testPins[rig.valve], "STOP contact has not debounced yet");
                rig.report(160);
            }
            require(!testPins[rig.valve] && !testPins[5] && seq() == previous + 1 &&
                        last().outcome == uint8_t(Outcome::Stopped), "physical STOP wins even when cutoff arrives on the same pass");
            rig.report(160);
            testMillis += 2100;
            rig.report(160);
            require(!testPins[rig.valve] && !requestedTare, "a held STOP and late readings cannot start another shot");
            rig.key(stopKey, false);
        }

        enum class Gap { BeforeClose, AfterClose };
        for (auto gap : {Gap::BeforeClose, Gap::AfterClose})
        {
            const auto previous = seq();
            token = rig.pour(0);
            testMillis += shots::minimumMs;
            rig.report(99, token, gap == Gap::BeforeClose);
            require(!testPins[rig.valve] && seq() == previous + unsigned(gap == Gap::BeforeClose),
                    "a fresh cutoff always closes; only an uninterrupted shot awaits settlement");
            // A silent interval can end with a current value without a BLE disconnect.
            rig.report(122, token, gap == Gap::AfterClose);
            require(!testPins[rig.valve] && seq() == previous + 1 && last().weight == 99 && last().correction == 1,
                    "a gap either side of closure keeps the closing weight and excludes incomplete settlement");
        }
        token = rig.pour(0);
        rig.report(98, token);
        require(testPins[rig.valve], "recovery and incomplete settlement did not increase the correction");
        rig.report(99, token);
        require(!testPins[rig.valve], "recovery and incomplete settlement did not decrease the correction");
        rig.lose();
    }
}

void learningRecovery()
{
    using Calibration = doses::Calibration;
    using diagnostics::Code;
    using diagnostics::journal;
    for (int group : activeGroups)
    for (bool calibration : {false, true})
    for (bool settling : {false, true})
    {
        ScaleRig rig{group};
        const auto original = testBlobs.at("DOSE_CFG");
        const auto calibrationKey = group == 1 ? "FM_PPL_1" : "FM_PPL_2";
        const auto meter = testStorage[calibrationKey];
        // Connect/arm through the same command queue the phone uses.
        if (calibration)
        {
            calibrate(1, group);
            rig.report(1200);
        }
        else
        {
            teach(1);
            loop();
            teach(2, 180);
            rig.report(1200);
        }
        const auto token = rig.pour(calibration ? stopKey : 0);
        if (settling)
        {
            const auto &meterInput = testInterrupts[group == 1 ? 16 : 35];
            for (int i = 0; i < 20; ++i)
                meterInput.callback(meterInput.context);
            rig.report(calibration ? doses::calibrationTenths : 180, token);
            require(!testPins[rig.valve] && rig.control.forGroup(rig.group).phase() == scale::Phase::Settling,
                    "learning valves close before their measurements settle");
        }
        const auto count = journal.entries().totals[unsigned(Code::ScaleAborted)].count;
        rig.lose();
        require(!testPins[rig.valve] && !testPins[5] && !rig.control.forGroup(rig.group).activeGroup() && !state.programming.busy() &&
                    journal.entries().totals[unsigned(Code::ScaleAborted)].count == count + 1 &&
                    (calibration ? rig.control.calibrationState() == Calibration::Failed :
                                   published().activity.teaching == scale::Program::Failed),
                "disconnect fails the learning session whether pouring or settling");
        rig.report(calibration ? doses::calibrationTenths : 180, token);
        require(!testPins[rig.valve] && testBlobs.at("DOSE_CFG") == original && testStorage[calibrationKey] == meter,
                "late data cannot reopen water or overwrite a stored dose or calibration");
    }
}

void cancelLearningPour()
{
    using scale::Program;
    using doses::Calibration;
    for (int group : activeGroups)
    for (bool calibration : {false, true})
    {
        ScaleRig rig{group};
        ScaleRig other{3 - group};
        const auto original = testBlobs.at("DOSE_CFG");
        const auto calibrationKey = group == 1 ? "FM_PPL_1" : "FM_PPL_2";
        const auto meter = testStorage.at(calibrationKey);
        if (calibration)
            calibrate(1, group);
        else
        {
            teach(1);
            rig.report(1250);
            teach(2, 180);
        }
        rig.report(1250);
        require(!testPins[rig.valve] && !testPins[5], "arming waits for a physical key without opening water");
        const auto token = rig.pour(calibration ? stopKey : 0);
        if constexpr (groupCount == 2)
        {
            other.key(stopKey, true, 20);
            other.key(stopKey, false);
            require(testPins[other.valve], "unrelated Continuous pours alongside learning");
        }
        networkCommand = homeAssistant::detailsCommand("cancel_arm", "PRESS");
        require(networkCommand.kind == network::Command::Kind::CancelArm, "test sends the advertised HA command");
        rig.report(80, token);
        rig.report(80, token);
        require(testPins[rig.valve], "HA can disarm but cannot stop an active learning pour");

        // The other workflow (or a stale calibration screen for the other group) cannot stop this pour.
        if (calibration)
        {
            teach(0);
            rig.report(80, token);
            calibrate(0, other.group);
        }
        else
            calibrate(0, group);
        rig.report(80, token);
        rig.report(80, token);
        require(testPins[rig.valve], "Cancel must match the learning workflow and calibration group");
        if (calibration) calibrate(2, group);
        else teach(3);
        rig.report(80, token);
        rig.report(80, token);
        require(commandResult() == Result::Ok && testPins[rig.valve], "screen exit cannot stop an active session");

        // The app's two Cancel packets arrive after the current pass has committed its outputs.
        if (calibration)
            calibrate(0, group);
        else
            teach(0);
        rig.report(80, token);
        require(commandResult() == Result::Ok && (calibration ? published().activity.calibration == uint8_t(Calibration::Failed)
                                                             : published().activity.teaching == Program::Failed),
                "the machine acknowledges Cancel and fails only the matching learning session");
        rig.report(80, token);
        require(!testPins[rig.valve] && !rig.control.forGroup(rig.group).activeGroup() && !state.programming.busy(),
                "app Cancel closes the learning valve on the next machine pass");
        require(testPins[5] == (groupCount == 2), "the shared pump remains on only for the unrelated pour");
        if constexpr (groupCount == 2)
        {
            require(testPins[other.valve], "app Cancel leaves the unrelated group valve open");
            other.key(stopKey, true);
            other.key(stopKey, false);
        }
        rig.report(calibration ? doses::calibrationTenths : 180, token);
        testMillis += 1500;
        rig.report(calibration ? doses::calibrationTenths : 180, token);
        require(!testPins[rig.valve] && !testPins[5] && testBlobs.at("DOSE_CFG") == original && testStorage.at(calibrationKey) == meter,
                "later weights cannot reopen water or replace the saved dose or calibration");
    }
}

struct RestoreReadHook
{
    int (*previous)(int) = testDigitalReadHook;
    ~RestoreReadHook() { releasePanel(); testDigitalReadHook = previous; testTimerEpochMs = 0; }
};

void assignDualScales(PreferenceHelper &store, const scale::Identity &left, const scale::Identity &right)
{
    auto &control = machineSettings.scale;
    auto duplicate = right;
    duplicate.driver = left.driver;
    require(control.setScaleAssignments(right, duplicate, false, store) == CommandResult::Invalid, "one peer cannot serve two independent slots");
    duplicate.addressType = 255;
    require(control.setScaleAssignments(right, duplicate, false, store) == CommandResult::Invalid, "the second identity must be valid independently");
    require(control.setScaleAssignments(left, right, false, store) == CommandResult::Ok, "save the pair");
    const auto saved = testBlobs.at("SCALE_ID");
    scale::Identity loaded{};
    std::optional<scale::Identity> second;
    using Read = PreferenceHelper::Read;
    require(saved.size() == 17 && store.readScaleIdentity(loaded, second) == Read::Loaded && loaded == left && second == right,
            "both physical assignments survive storage reload");
    for (unsigned invalid : {0u, 1u, 2u, 3u})
    {
        auto &record = testBlobs.at("SCALE_ID");
        if (invalid == 0) record[0] = 3;
        if (invalid == 1) record.pop_back();
        if (invalid == 2) record.back() = char(255);
        if (invalid == 3) std::copy_n(record.begin() + 1, 8, record.begin() + 9);
        require(store.readScaleIdentity(loaded, second) == Read::Unreadable, "reject a corrupt pair as a unit");
        record = saved;
    }
    loop();
    loop();
    const auto writes = testBlobWrites;
    require(control.setScaleAssignments(left, right, false, store) == CommandResult::Ok && testBlobWrites == writes,
            "saving the same pair does not write or reconnect");
    testFailWrite = true;
    require(control.setScaleAssignments(right, left, false, store) == CommandResult::StorageError && testBlobs.at("SCALE_ID") == saved,
            "failed assignment replacement keeps the old pair");
    testFailWrite = false;
    loop();
    require(scaleWanted && secondScaleWanted && matches(radioIdentity, left) && matches(secondRadioIdentity, right),
            "the loop starts both saved peers");
    auto &dose = machineSettings.dose;
    require(dose.setTarget(Preset(0), DoseMode::BrewByWeight, 150, false) == CommandResult::Ok && dose.setTarget(Preset(0), DoseMode::BrewByWeight, 100, false) == CommandResult::Ok,
            "reset both correction windows for the test button");
}

struct DualScaleRig
{
    uint32_t leftTare = 0;
    uint32_t rightTare = 0;

    void weigh(int l, int r, unsigned polls = 1, scale::Link primaryLink = scale::Link::Ready) const
    {
        for (unsigned i = 0; i < polls; ++i)
        {
            scaleSample = {primaryLink, l, millis(), leftTare};
            secondScaleSample = {scale::Link::Ready, r, millis(), rightTare};
            loop();
        }
    }

    void tareBoth();
    void openBoth();
    void ordinaryShots();
    void calibrationCutoff();
    void timedLearning();
};

void DualScaleRig::tareBoth()
{
    leftTare = rightTare = 0;
    for (auto &panel : panelKeys) panel[0] = true;
    weigh(1100, 900, 20);
    releasePanel();
    weigh(1100, 900, 3);
    leftTare = requestedTare;
    rightTare = secondRequestedTare;
    require(leftTare && rightTare && !testPins[4] && !testPins[2] && !testPins[5], "both tare before opening water");
}

void DualScaleRig::openBoth()
{
    tareBoth();
    weigh(0, 9, 12);
    require(testPins[4] && !testPins[2] && testPins[5], "primary zero opens only its own valve");
    weigh(15, 0, 12);
    require(testPins[4] && testPins[2] && testPins[5], "secondary zero permits concurrent water");
    testMillis += shots::minimumMs;
}

void DualScaleRig::ordinaryShots()
{
    auto &control = machineSettings.scale;
    const auto seq = [] { return shots::newest(shotHistory.entries()); };
    const auto record = [](uint32_t seq) { return shotHistory.entries().records[seq % shots::capacity]; };
    auto before = seq();
    openBoth();
    const auto &primaryLive = stateHandler.liveShot(1);
    const auto &secondaryLive = stateHandler.liveShot(2);
    require(primaryLive.id() && secondaryLive.id() && primaryLive.id() != secondaryLive.id() &&
                primaryLive.at(0).weight == 0 && secondaryLive.at(0).weight == 0,
            "each applied opening captures its own tare baseline and durable ID");
    weigh(38, 71);
    require(primaryLive.at(primaryLive.nextIndex() - 1).weight == 38 &&
                secondaryLive.at(secondaryLive.nextIndex() - 1).weight == 71,
            "overlapping live samples use each group's own fresh reading");
    constexpr int leftCutoff = 100;
    constexpr int rightCutoff = 100;
    weigh(leftCutoff, rightCutoff - 1);
    require(!testPins[4] && testPins[2] && testPins[5], "primary cutoff leaves secondary water on");
    weigh(leftCutoff + 5, rightCutoff);
    require(!testPins[2] && !testPins[5] && seq() == before, "both closed records wait for their own plateaus");
    require(!primaryLive.active() && !secondaryLive.active() &&
                primaryLive.at(primaryLive.nextIndex() - 1).weight == leftCutoff &&
                secondaryLive.at(secondaryLive.nextIndex() - 1).weight == rightCutoff,
            "each live ring records its own closing weight before settlement");
    testMillis += 600;
    weigh(leftCutoff + 10, rightCutoff + 8);
    testMillis += 900;
    weigh(leftCutoff + 15, rightCutoff + 8);
    require(seq() == before, "a later settlement cannot overtake an earlier closure");
    testMillis += 600;
    weigh(leftCutoff + 15, rightCutoff + 40);
    require(seq() == before + 2 && record(before + 1).group == 1 && record(before + 1).weight == leftCutoff + 15 &&
                record(before + 2).group == 2 && record(before + 2).weight == rightCutoff + 8,
            "history keeps closure order and freezes each settled weight independently");

    before = seq();
    openBoth();
    constexpr int l = 15;
    constexpr int r = 8;
    require(control.forGroup(1).lastShotCorrection() == l && control.forGroup(2).lastShotCorrection() == r,
            "the same button learns a separate correction on each group");
    auto &journal = diagnostics::journal;
    constexpr auto lost = diagnostics::Code::ScaleReadingLost;
    const auto &warningCount = journal.entries().totals[unsigned(lost)].count;
    const auto warnings = warningCount;
    secondScaleSample = {scale::Link::Scanning, 0, millis()};
    scaleSample = {scale::Link::Ready, 100 - l - 1, millis(), leftTare};
    loop();
    require(testPins[4] && testPins[2] && testPins[5] && !secondRequestedTare,
            "a secondary outage leaves both ordinary shots flowing without re-tare");
    loop();
    require(warningCount == warnings + 1 && journal.activeContexts(lost) == (1u << 2),
            "repeated polls of one outage warn once for group two only");
    rightTare = 0;
    weigh(100 - l, 100 - r - 1);
    require(!testPins[4] && testPins[2] && testPins[5], "a fresh below-cutoff reading resumes only the recovering shot");
    require(!journal.activeContexts(lost), "a fresh secondary reading clears its warning");
    weigh(100 - l + 8, 100 - r + 1);
    require(!testPins[2] && !testPins[5], "the recovering shot uses its original corrected cutoff");
    testMillis += 1500;
    weigh(100 - l + 8, 100 - r + 10);
    require(seq() == before + 2 && record(before + 1).correction == l && record(before + 2).correction == r &&
                record(before + 1).weight == 100 - l + 8 && record(before + 2).weight == 100 - r + 1,
            "the healthy shot settles while the recovered shot records its closing weight");
    testMillis += 600;
    weigh(100 - l + 8, 100 - r + 10);
    const auto &secondaryCorrection = machineSettings.dose.settings().corrections[1][0];
    require(secondaryCorrection.offsetTenths(rightCutoff) == r, "the interrupted secondary shot cannot teach its correction");

    openBoth();
    weigh(100, 100);
    require(!control.anyActive() && !state.groupValveOpen(), "ordinary shots release both groups at cutoff");
    panelKeys[panelGroups - 1][0] = true;
    weigh(105, 113, 3);
    auto activity = published().activity;
    require(!control.owns(1) && control.owns(2) &&
                activity.groups[0].phase == scale::Phase::Settling && activity.groups[0].tenths == 105 &&
                activity.groups[1].phase == scale::Phase::Taring && activity.groups[1].tenths == 113,
            "each channel publishes its own weight while the first settles and the second tares");
    panelKeys[0][0] = true;
    weigh(105, 113, 3);
    activity = published().activity;
    require(control.owns(1) && activity.groups[0].phase == scale::Phase::Taring && !state.groupValveOpen(),
            "settling must not block a fresh dose on its own group");
    releasePanel();
    weigh(105, 113, 3);
    for (auto &panel : panelKeys) panel[stopKey] = true;
    weigh(105, 113, 3);
    releasePanel();
    weigh(105, 113, 3);
}

void DualScaleRig::calibrationCutoff()
{
    auto &control = machineSettings.scale;
    const auto settings = testBlobs.at("DOSE_CFG");
    require(control.calibrate(1, 2) == CommandResult::Ok, "arm the secondary calibration");
    leftTare = rightTare = 0;
    panelKeys[0][0] = panelKeys[panelGroups - 1][stopKey] = true;
    weigh(1100, 900, 20);
    releasePanel();
    weigh(1100, 900, 3);
    leftTare = requestedTare;
    rightTare = secondRequestedTare;
    require(leftTare && rightTare, "secondary calibration and primary dose each use their own tare");
    require(published().activity.groups[0].phase == scale::Phase::Taring && published().activity.groups[1].phase == scale::Phase::Taring,
            "the activity reports both independent tares");
    weigh(0, 0, 12);
    require(testPins[4] && testPins[2] && testPins[5], "both openings can share the pump");
    secondScaleSample = {scale::Link::Scanning, 0, millis()};
    loop();
    require(testPins[4] && !testPins[2] && testPins[5], "losing the secondary scale preserves primary water");
    require(control.calibrationState() == doses::Calibration::Failed && testBlobs.at("DOSE_CFG") == settings,
            "a lost calibration cannot save or change the other dose");
    ScaleRig{1}.key(stopKey, true);
    ScaleRig{1}.key(stopKey, false);
}

void DualScaleRig::timedLearning()
{
    auto &dose = machineSettings.dose;
    require(dose.setMode(DoseMode::Timed, false) == CommandResult::Ok &&
                dose.setTargets(DoseMode::Timed, {345, 0, 0, 0}) == CommandResult::Ok,
            "switch both heads to Timed mode and give the competing key a preset");
    teach(1);
    loop();
    teach(2, 200);
    leftTare = rightTare = 0;
    weigh(1100, 900);
    for (auto &panel : panelKeys) panel[0] = true;
    weigh(1100, 900, 20);
    releasePanel();
    weigh(1100, 900, 3);
    require(requestedTare && !secondRequestedTare && !testPins[4] && !testPins[2],
            "simultaneous keys take one programming arm and start no other preset");
    teach(0);
    loop();
    loop();
    teach(1);
    weigh(1100, 900, 2, scale::Link::Scanning); // Accept Open, then poll the newly enabled radios.
    require(published().activity.groups[1].link == scale::Link::Ready && published().activity.teaching == scale::Program::Open &&
                published().activity.groups[1].tenths == 900 && published().activity.groups[1].phase == scale::Phase::Idle,
            "the open program reports the ready secondary scale without claiming a group");
    teach(2, 200);
    weigh(1100, 900, 1, scale::Link::Scanning);
    require(published().activity.groups[1].link == scale::Link::Ready && published().activity.teaching == scale::Program::Armed,
            "the program arms with only the secondary scale ready");
    panelKeys[0][0] = true;
    panelKeys[panelGroups - 1][0] = true;
    weigh(1100, 900, 20, scale::Link::Scanning);
    releasePanel();
    weigh(1100, 900, 3, scale::Link::Scanning);
    rightTare = secondRequestedTare;
    require(rightTare && !requestedTare && !testPins[4] && !testPins[2] && published().activity.groups[1].phase == scale::Phase::Taring,
            "the secondary claims the arm when both keys are pressed and the primary scale is unavailable");
    static uint32_t openedAt;
    testGpioChangeHook = [] { if (testPins[2] && !openedAt) openedAt = millis(); };
    openedAt = 0;
    weigh(1100, 0, 12);
    testGpioChangeHook = nullptr;
    require(openedAt && !testPins[4] && testPins[2] && testPins[5], "only the secondary learning valve opens");
    panelKeys[0][stopKey] = true;
    weigh(1100, 0, 20);
    releasePanel();
    weigh(1100, 0, 3);
    require(testPins[4] && testPins[2], "manual water can overlap secondary Timed learning");
    const auto &manual = stateHandler.liveShot(1);
    require(manual.active() && manual.at(0).weight == shots::unknownWeight,
            "manual Continuous opens without recording the dedicated scale's fresh reading");
    testInterrupts[16].callback(testInterrupts[16].context);
    testMillis += shots::LiveShot::intervalMs;
    weigh(1250, 0);
    const auto sample = manual.at(manual.nextIndex() - 1);
    require(sample.weight == shots::unknownWeight && sample.pulses == 1 && sample.elapsedMs >= shots::LiveShot::intervalMs,
            "manual Continuous samples time and pulses without sampling the scale");
    testMillis += 1234;
    const auto cutoffAt = millis();
    weigh(1100, 200);
    require(!testPins[2] && dose.settings().targets[0] == 345, "Timed still waits for a valid settled weight");
    testMillis += 1500;
    weigh(1100, 201);
    require(testPins[4] && testPins[5] && dose.settings().targets[0] == 345 &&
                published().activity.teaching == scale::Program::Saving,
            "the secondary result settles but waits for primary manual water to stop before saving");
    panelKeys[0][stopKey] = true;
    weigh(1100, 201, 20);
    releasePanel();
    weigh(1100, 201, 3);
    const auto closing = manual.at(manual.nextIndex() - 1);
    require(!manual.active() && closing.weight == shots::unknownWeight && closing.elapsedMs > sample.elapsedMs && closing.pulses == 1,
            "manual Continuous records the closing sample without a weight even after STOP clears the button");
    require(dose.settings().targets[0] == cutoffAt - openedAt && published().activity.teaching == scale::Program::Saved,
            "secondary learning saves the valve-open interval without counting tare, settlement, or pulses");
}

void timedLiveWeights()
{
    auto &dose = machineSettings.dose;
    auto &control = machineSettings.scale;
    require(dose.setTargets(DoseMode::Timed, {4000, 0, 0, 0}) == CommandResult::Ok, "set a normal Timed dose for live sampling");
    // Open keeps the scale connected without arming it to take over the next dose.
    require(control.program(scale::Program::Open, 0) == CommandResult::Ok, "connect the scale without arming a weight dose");
    const auto weigh = [](int tenths, uint32_t age = 0) {
        scaleSample = {scale::Link::Ready, tenths, millis() - age};
        loop();
    };
    panelKeys[0][0] = true;
    for (int i = 0; i < 20; ++i) weigh(42);
    releasePanel();
    for (int i = 0; i < 3; ++i) weigh(42);
    const auto &live = stateHandler.liveShot(1);
    require(live.active() && live.at(0).weight == 42 && !control.owns(1),
            "the Timed dose samples a fresh scale without claiming it or taring");

    const auto expectWeight = [&](int reading, int16_t expected, uint32_t age = 0) {
        const auto next = live.nextIndex();
        testMillis += shots::LiveShot::intervalMs;
        weigh(reading, age);
        require(live.active() && live.nextIndex() == next + 1 && live.at(next).weight == expected,
                "the Timed dose appends the expected live sample without stopping water");
    };
    expectWeight(INT16_MIN - 1, shots::unknownWeight);
    expectWeight(INT16_MIN + 1, INT16_MIN + 1);
    expectWeight(INT16_MAX + 1, shots::unknownWeight);
    expectWeight(INT16_MAX, INT16_MAX);
    expectWeight(42, shots::unknownWeight, scale::staleAfterMs);
    ScaleRig{1}.key(stopKey, true);
    ScaleRig{1}.key(stopKey, false);
    require(control.program(scale::Program::Idle, 0) == CommandResult::Ok && !live.active(), "stop the Timed dose and close the session");
}

void dualWeightShots(PreferenceHelper &store, const scale::Identity &left, const scale::Identity &right)
{
    auto &control = machineSettings.scale;
    if constexpr (groupCount == 1)
    {
        require(control.setScaleAssignments(left, right, false, store) == CommandResult::Invalid, "S27 cannot assign two scales");
        scale::Identity ignored{};
        std::optional<scale::Identity> second;
        require(store.writeScaleIdentity(left, right) && store.readScaleIdentity(ignored, second) == PreferenceHelper::Read::Unreadable,
                "S27 refuses a dual record carried over from an M29");
        require(store.writeScaleIdentity(right), "restore the original shared record");
        return;
    }
    assignDualScales(store, left, right);
    DualScaleRig rig;
    rig.ordinaryShots();
    rig.calibrationCutoff();

    rig.weigh(143, 257);
    require(control.forGroup(1).liveWeight(millis()) == 143 && control.forGroup(2).liveWeight(millis()) == 257,
            "both channels have distinct fresh readings immediately before the swap");
    scaleClosingPolls = 1;
    require(control.setScaleAssignments(right, left, false, store) == CommandResult::Ok, "swap assignments as a pair");
    require(control.forGroup(1).liveWeight(millis()) == shots::unknownWeight &&
                control.forGroup(2).liveWeight(millis()) == shots::unknownWeight,
            "live sampling cannot use the old peer readings during a scale handoff");
    loop();
    require(!scaleWanted && !secondScaleWanted && matches(radioIdentity, left) && matches(secondRadioIdentity, right),
            "both slots stay paused while either old worker closes");
    loop();
    require(!scaleWanted && !secondScaleWanted && matches(radioIdentity, right) && matches(secondRadioIdentity, left),
            "the radio sees a complete swapped pair before resuming");
    rig.timedLearning();
    timedLiveWeights();

    require(machineSettings.dose.setMode(DoseMode::BrewByWeight, false) == CommandResult::Ok, "return to Brew for the shared radio check");
    require(control.setScaleAssignments(right, std::nullopt, false, store) == CommandResult::Ok, "restore the shared assignment");
    loop();
    loop();
    require(scaleWanted && !secondScaleWanted && !secondRadioIdentity, "shared assignment enables only one radio");
}

void sharedScaleLiveWeights()
{
    const auto weigh = [](int tenths) {
        scaleSample = {scale::Link::Ready, tenths, millis()};
        loop();
    };
    const auto continuous = [&](bool one, bool two = false) {
        panelKeys[0][stopKey] = one;
        if constexpr (groupCount == 2)
            panelKeys[1][stopKey] = two;
        for (int i = 0; i < 20; ++i) weigh(42);
        releasePanel();
        for (int i = 0; i < 3; ++i) weigh(42);
    };
    const auto latest = [](int group) {
        const auto &live = stateHandler.liveShot(group);
        return live.at(live.nextIndex() - 1).weight;
    };
    continuous(true);
    require(state.groupOne.open() && latest(1) == shots::unknownWeight,
            "manual Continuous ignores a fresh scale reading on either machine");
    testMillis += 250;
    weigh(42);
    require(latest(1) == shots::unknownWeight, "manual Continuous stays unweighed after opening");
    if constexpr (groupCount == 2)
    {
        continuous(false, true);
        testMillis += 250;
        weigh(42);
        require(state.groupTwo.open() && latest(1) == shots::unknownWeight && latest(2) == shots::unknownWeight,
                "two manual pours must not copy a shared scale reading into both curves");
        continuous(true, true);
        require(latest(1) == shots::unknownWeight && latest(2) == shots::unknownWeight,
                "simultaneous closure cannot attribute the pre-close reading to either group");
    }
    else
        continuous(true);
    require(!state.groupValveOpen(), "the manual test pours leave both valves closed");
}

using diagnostics::Code;
using diagnostics::journal;
using Kind = network::Command::Kind;
constexpr scale::Identity bootScale{{0x21, 0x9d, 0xe2, 0x67, 0xd3, 0x74}, 0, scale::Driver::Acaia};
constexpr scale::Identity replacementScale{{0x74, 0xd3, 0x67, 0xe2, 0x9d, 0x21}, 1, scale::Driver::Bookoo};

void checkBootAndHardware(PreferenceHelper &bootStore, diagnostics::Journal &previous)
{
    for (int pin = 0; pin < 64; ++pin)
        require(!testPinIsGpio[pin], "constructors of the global objects must not touch any pin");
    releasePanel();
    testDigitalReadHook = readPanelPin;
    testStorage.clear();
    testBlobs.clear();
    testFailOpen = testFailWrite = false;
    testProbe = 0;
    testMillis = 1;
    for (auto &interrupt : testInterrupts)
        interrupt = {};
    testPinModes[16] = testPinModes[35] = -1;

    require(bootStore.writeDoseSettings({DoseMode::Volumetric, {3, 4, 5, 6}}) == PreferenceHelper::DoseWrite::Saved,
            "seed the stored presets for the next boot");
    require(bootStore.writeScaleIdentity(bootScale), "seed an assignment saved by the previous boot");
    previous.begin(bootStore, ESP_RST_POWERON, "previous-image");
    previous.persist(bootStore, true);
    testResetReason = ESP_RST_BROWNOUT;
    testLoopWdtEnabled = false;
    testFailLoopWdt = true;
    setup();
    loop();
    loop();
    require(diagnostics::health(stateHandler).resetReason == ESP_RST_BROWNOUT, "boot health exposes the actual reset reason");
    testResetReason = ESP_RST_POWERON;
    previous.begin(bootStore, ESP_RST_POWERON, "readback");
    const auto &afterReset = previous.entries();
    require(afterReset.size == 2 && afterReset.events[0].code == Code::AbnormalReset &&
                afterReset.events[0].measurement == ESP_RST_BROWNOUT && afterReset.events[0].at.boot == 2 &&
                std::string(afterReset.events[0].firmware) == "previous-image" &&
                afterReset.events[1].code == Code::WatchdogUnavailable,
            "setup persists abnormal reset attribution and failed watchdog registration even when disabled");
    require(!bleStarted && !updatePolled && testPins[17] == LOW && Serial.lastLine.find("watchdog") != std::string::npos,
            "a failed loop watchdog registration must report the fault and disable operation and OTA");
    std::vector relays{4, 5, 15, 18};
#if defined(BREWPILOT_MACHINE_LA_CIMBALI_M29_SELECT)
    relays.push_back(2);
#endif
    for (int pin : relays)
        require(testPinModes[pin] == OUTPUT && testPins[pin] == outputOff,
                "watchdog registration failure must leave all relays inactive");
    testFailLoopWdt = false;
    for (auto failure : {InterruptFailure::Service, InterruptFailure::Edge, InterruptFailure::Handler})
    {
        interruptFailure = failure;
        setup();
        loop();
        require(!bleStarted && !updatePolled && Serial.lastLine.find("Flow interrupts") != std::string::npos,
                "an unavailable flow counter prevents machine operation");
        const auto &log = journal.entries();
        require(log.events[log.size - 1].code == Code::FlowSetup &&
                    log.totals[unsigned(Code::FlowSetup)].count == unsigned(failure),
                "each failed interrupt setup emits one FlowSetup occurrence");
    }
    interruptFailure = InterruptFailure::None;
    fake::failMac = true;
    setup();
    fake::failMac = false;
    require(!networkStarted && !bleStarted && Serial.lastLine.find("Factory MAC unavailable") != std::string::npos,
            "without a factory MAC neither radio starts");
    for (auto &interrupt : testInterrupts)
        interrupt = {};
    setup();
    require(matches(machineSettings.scale.scaleIdentity(), bootScale) && !radioIdentity,
            "boot restores the persisted identity before handing it to the radio");
    const auto offline = diagnostics::health(stateHandler);
    require(offline.resetReason == ESP_RST_POWERON && offline.boot == 6 && offline.wifiRssi == 0 &&
                offline.freeHeap == 43800 && offline.minimumHeap == 32100 && !offline.probe.sampled &&
                offline.storageStatsAvailable && offline.nvsUsed == 91 && offline.nvsFree == 401 && offline.nvsTotal == 630 &&
                std::string(offline.hardware) == "9.8" && std::string(offline.firmware) == "v7.6.5-test" &&
                std::string(offline.machine) == build::machine, "health distinguishes unsampled inputs and reports build and storage");
    require(networkStarted && bleStarted, "setup must start the network and BLE on every machine");
    require(bleLine == Serial.lastLine && bleLine.find("[NVS] [loopTask] ") == 0, "USB and BLE must share tagged logs");
    testTaskName = "network";
    appLog("WIFI", "%s", std::string(220, 'x').c_str());
    testTaskName = "loopTask";
    require(bleLine == Serial.lastLine && bleLine == "[WIFI] [network] " + std::string(174, 'x') + "\n",
            "long messages must retain the current task and a final newline in one BLE queue entry");
    require(testLoopWdtEnabled, "setup must enable the loop watchdog so a hung loop reboots");
    // Outputs come first: every relay (and on the S27 every LED) is driven inactive before any other pin is claimed.
    auto outputs = relays;
#if defined(BREWPILOT_MACHINE_RANCILIO_S27)
    require(!testPinIsGpio[2] && !testPinIsGpio[35], "S27 must never claim the absent valve or meter pins");
    outputs.insert(outputs.end(), {33, 32, 19, 13, 14});
#endif
    require(testClaimOrder.size() > outputs.size(), "setup claims the outputs and then the inputs");
    for (size_t i = 0; i < outputs.size(); ++i)
        require(std::find(outputs.begin(), outputs.end(), testClaimOrder[i]) != outputs.end(),
                "setup must claim every output before any input or probe pin");
    require(testPinModes[34] == INPUT && testPinModes[17] == OUTPUT && testPins[17] == LOW,
            "setup claims the boiler probe pins with the probe voltage off");
    require(testPinModes[12] == INPUT_PULLUP && testPinModes[23] == INPUT, "setup configures the panel inputs");
#if defined(BREWPILOT_MACHINE_LA_CIMBALI_M29_SELECT)
    for (int pin : {33, 32, 13, 14, 19})
        require(testPinModes[pin] == INPUT, "M29 scan rows idle high-Z after setup");
#endif
#if defined(BREWPILOT_MACHINE_RANCILIO_S27)
    for (int pin : {33, 32, 19, 13, 14})
        require(testPinModes[pin] == OUTPUT && testPins[pin] == HIGH, "S27 LEDs must start off");
    for (int pin : {27, 26, 25, 36, 23})
        require(testPinModes[pin] == INPUT, "S27 dose and tea contacts use external pull-ups");
#endif
    for (int pin : relays)
        require(testPinModes[pin] == OUTPUT && testPins[pin] == outputOff,
                "all installed valves and the pump must be inactive on boot");
    require(pulseTarget(machineSettings, Event::LEFT_SINGLE_ESPRESSO) == 3,
            "boot must restore the stored dose before the first loop");
    require(testPinModes[16] == INPUT && (testPinModes[35] == INPUT) == bool(GROUP_TWO_ACTIVE),
            "setup must configure the flow meter input of each active group only");
    unsigned registrations = 0;
    for (const auto &interrupt : testInterrupts)
        registrations += interrupt.registrations;
    if constexpr (machineConfig.hasFlowMeters)
    {
        const unsigned groupTwo = GROUP_TWO_ACTIVE;
        require(registrations == 1 + groupTwo && testInterrupts[16].registrations == 1 &&
                    testInterrupts[35].registrations == groupTwo && testInterrupts[16].callback &&
                    bool(testInterrupts[35].callback) == bool(groupTwo) && testInterrupts[16].mode == GPIO_INTR_NEGEDGE &&
                    (testInterrupts[35].mode == GPIO_INTR_NEGEDGE) == bool(groupTwo),
                "setup must attach one falling-edge interrupt per active group's flow meter, and none otherwise");
    }
    else
    {
        require(registrations == 0, "flowmeter-disabled setup must not register interrupts");
    }
}

void checkProbeAndOtaReadiness()
{
    for (auto &group : panelKeys)
        group[0] = true;
    loop();
    loop();
    require(!state.groupOne.open() && !state.groupTwo.open() && testPins[5] == outputOff,
            "a key held across boot starts nothing until it is released");
    for (auto failure : {AdcFailure::Unit, AdcFailure::Config, AdcFailure::None})
    {
        testAdcFailure = failure;
        if (failure != AdcFailure::Unit)
        {
            testMillis += 2001;
            loop();
        }
        testMillis += 50;
        loop();
        require(testPins[17] == LOW && !state.outputs().fill, "every conversion attempt must remove probe power");
        if (failure != AdcFailure::None)
            require(Serial.lastLine.find("ADC error") != std::string::npos, "ADC setup failures must be reported");
        loop();
        require(updateReady == (failure == AdcFailure::None), "only a valid wet conversion permits OTA after boot");
    }
    const auto probe = diagnostics::health(stateHandler).probe;
    require(probe.sampled && probe.status == ESP_OK && probe.raw == 0 &&
                journal.entries().totals[unsigned(Code::ProbeRead)].count == 1 && !journal.activeContexts(Code::ProbeRead),
            "ADC failure is recorded once until a valid sample clears it");
    releasePanel();
    loop();
}

void checkPanelDebounceAndBusyEdits()
{
    const uint32_t before = testMillis;
    for (auto &group : panelKeys)
        group[0] = true;
    loop();
    require(testMillis == before + 10, "firmware loop must delay 10 milliseconds");
    // A bounce: the contact opens again before the debounce time has passed.
    releasePanel();
    loop();
    loop();
    loop();
    require(!state.groupOne.open() && !state.groupTwo.open(), "a key read once is not a press");
    for (auto &group : panelKeys)
        group[0] = true;
    loop();
    loop();
    require(!state.groupOne.open() && !state.groupTwo.open(), "a press counts only after 20 ms");
    loop();
#if defined(BREWPILOT_MACHINE_RANCILIO_S27)
    require(!state.groupOne.open(), "wait for a possible backflush before opening the valve");
    releasePanel();
    loop();
    loop();
    loop();
#endif
    require(state.groupOne.open() && testPins[4] == outputOn && testPins[5] == outputOn,
            "accepted dose must drive the group one valve and pump");
    require(state.groupTwo.open() == bool(GROUP_TWO_ACTIVE),
            "a physical group two dose must start through the firmware loop exactly when group two exists");
    releasePanel();
    networkCommand = acceptanceCleaningCommand();
    machineRequest = doseTargets(machineSettings.dose, {10, 20, 30, 40});
    loop();
    require(machineSettings.cleaning.settings().cycles != 255 && commandResult() == Result::Busy && storedDoses(3, 4, 5, 6),
            "an active dose must reject network cleaning and BLE target changes");
    sendCommands({{Kind::Target, 0, 150}, {Kind::Dose, 0, 55}});
    require(published().mode == DoseMode::Volumetric &&
                storedDoses(3, 4, 5, 6) && !testStorage.count("SCALE"),
            "an active dose must reject Home Assistant settings");
    machineSettings.queueLearnedDose(Preset::LeftDouble, 44);
    teach(1);
    loop();
    teach(2, 180);
    loop();
    require(commandResult() == Result::Busy && state.programming.busy(),
            "a queued keypad result prevents arming while a valve delays persistence");
    teach(0);
    loop();
}

void checkVolumetricShotCompletion()
{
    const time_t clockBefore = time(nullptr);
    testMillis += 5000; // Long enough to count as a shot.
    for (int i = 0; i < 3; ++i)
        testInterrupts[16].callback(testInterrupts[16].context);
    networkCommand = {Kind::CancelArm};
    loop();
    require(!state.groupOne.open(), "GPIO16 callbacks must finish group one's dose");
    if constexpr (GROUP_TWO_ACTIVE)
    {
        require(state.groupTwo.open(), "GPIO16 callbacks must not advance group two");
        require(shots::newest(shotHistory.entries()) == 1 && !testStorage.count("SHOT01"),
                "the finished shot is in the log, but not in flash while group two's valve is open");
        for (int i = 0; i < 3; ++i)
            testInterrupts[35].callback(testInterrupts[35].context);
        networkCommand = {Kind::Dose, 1, 999};
        loop();
        require(!state.groupTwo.open(), "GPIO35 callbacks must finish group two's dose");
    }
    require(busyAtDequeue && !commandsBusy && storedDoses(3, 44, 5, 6),
            "the final closure saves the reserved dose before reopening external admission");
    const time_t clockAfter = time(nullptr);
    const unsigned shotCount = 1 + GROUP_TWO_ACTIVE;
    require(shots::newest(shotHistory.entries()) == shotCount && testStorage.count("SHOT01") && !testStorage.count("SHOT02"),
            "the last closure publishes all shots but writes only the oldest to flash");
    loop();
    require(testStorage.count("SHOT02") == bool(GROUP_TWO_ACTIVE),
            "the next idle pass persists the second group's shot");
    for (unsigned seq = 1; seq <= shotCount; ++seq)
    {
        const auto &shot = shotHistory.entries().records[seq % shots::capacity];
        require(shot.seq == seq && shot.unixTime >= clockBefore && shot.unixTime <= clockAfter,
                "loop() stamps each shot with the wall clock");
    }
}

void checkSharedCommandSessions(protocol::Reply &lanReply)
{
    panelTea = true;
    loop();
    loop();
    loop();
    testMillis += 2000;
    machineRequest = doseTargets(machineSettings.dose, {10, 20, 30, 40});
    loop();
    require(state.programming.keypad() == ProgrammingTarget::TEA && commandResult() == Result::Busy,
            "entering programming must block a simultaneous scale change");
    releasePanel();
    machineRequest = doseTargets(machineSettings.dose, {10, 20, 30, 40});
    loop();
    require(commandResult() == Result::Busy && storedDoses(3, 44, 5, 6), "selection must block dose changes");
    sendCommands({{Kind::Target, 0, 150}, {Kind::Dose, 0, 55}});
    require(storedDoses(3, 44, 5, 6) && published().mode == DoseMode::Volumetric &&
                !testStorage.count("SCALE"),
            "Home Assistant settings must wait while programming is selected");
    const auto previousCycles = machineSettings.cleaning.settings().cycles;
    networkCommand = acceptanceCleaningCommand();
    loop();
    require(machineSettings.cleaning.settings().cycles == previousCycles && previousCycles != 255,
            "a cleaning command cannot change the count while programming owns the panel");
    machineRequest = {{protocol::version, uint8_t(protocol::Operation::SetTea), 17, 0, 0, 0, 1, 0, 0, 0, 12, 3}, 14};
    require(!lan::submit(17, machineRequest), "LAN cannot claim commands before HTTPS starts");
    lan::enableCommands(true);
    require(lan::submit(17, machineRequest) && !lan::submit(17, machineRequest), "LAN admits only one pending envelope");
    require(!lan::receive(lanReply), "the network task cannot execute the shared command");
    loop();
    require(machineReply.bytes[10] == uint8_t(protocol::Result::Busy),
            "the shared command channel blocks writes during keypad programming");
    require(lan::receive(lanReply) && lanReply.size == machineReply.size && lanReply.bytes == machineReply.bytes,
            "LAN and BLE validate busy writes identically, with separate sessions");

    const auto readBoth = [&](const protocol::Request &request) {
        machineRequest = request;
        require(lan::submit(17, request), "LAN admits the same read as BLE");
        loop();
        require(lan::receive(lanReply) && lanReply.size == machineReply.size && lanReply.bytes == machineReply.bytes &&
                    lanReply.bytes[10] == uint8_t(protocol::Result::Ok),
                "LAN and BLE return the same successful read during keypad programming");
    };
    readBoth({{protocol::version, uint8_t(protocol::Operation::ScaleAssignments), 17, 0, 0, 0, 2}, 10});
    constexpr uint8_t assignments[] = {1, 0x21, 0x9d, 0xe2, 0x67, 0xd3, 0x74, 0, uint8_t(scale::Driver::Acaia), 0};
    require(lanReply.size == 11 + sizeof(assignments) &&
                std::equal(std::begin(assignments), std::end(assignments), lanReply.bytes.begin() + 11),
            "op 16 reports the saved primary and absent secondary even while writes are blocked");

    const auto checkNamespace = [&](size_t minimumSize) {
        require(lanReply.size >= minimumSize, "the reply includes the new namespace and the existing fields");
        const auto *payload = lanReply.bytes.data() + 11;
        const auto &saved = testBlobs.at("SHOT_NAMESPACE");
        require(saved.size() == 8 && bytes::get<uint64_t>(payload) &&
                    std::equal(saved.begin(), saved.end(), lanReply.bytes.begin() + 11,
                               [](char stored, uint8_t wire) { return uint8_t(stored) == wire; }),
                "both links publish the durable history namespace");
    };
    readBoth({{protocol::version, uint8_t(protocol::Operation::History), 17, 0, 0, 0, 3}, 11});
    checkNamespace(21);
    require(lanReply.bytes[19] == 5, "the first namespaced history page scans five slots");
    readBoth({{protocol::version, uint8_t(protocol::Operation::Live), 17, 0, 0, 0, 4, 0, 0, 0, 1}, 27});
    checkNamespace(44);

    machineSettings.programming.release(ProgrammingTarget::TEA);
    networkCommand = acceptanceCleaningCommand();
    const protocol::Request readSettings{{protocol::version, uint8_t(protocol::Operation::Settings), 17, 0, 0, 0, 5}, 10};
    machineRequest = readSettings;
    require(lan::submit(17, readSettings), "LAN can queue the same read as BLE");
    loop();
    require(machineReply.size > 11 && machineReply.bytes[6] == 5 && !machineReply.bytes[10],
            "the same session can read settings after programming");
    require(lan::receive(lanReply) && lanReply.size == machineReply.size && lanReply.bytes == machineReply.bytes,
            "LAN and BLE return the same real settings envelope");
    const auto editSettings = lanReply;
    auto observerSettings = readSettings;
    observerSettings.bytes[2] = 0;
    observerSettings.bytes[6] = 42;
    require(lan::submit(17, observerSettings), "a second phone can read settings without a session");
    loop();
    require(lan::receive(lanReply) && lanReply.size == editSettings.size && lanReply.bytes[6] == 42 &&
                !lanReply.bytes[10] && std::all_of(lanReply.bytes.begin() + 11, lanReply.bytes.begin() + 15,
                                                  [](uint8_t byte) { return byte == 0; }) &&
                std::equal(lanReply.bytes.begin() + 15, lanReply.bytes.begin() + lanReply.size, editSettings.bytes.begin() + 15),
            "passive settings match the edit read without exposing its revision");
    require(lan::submit(17, readSettings), "duplicate admission reaches the common dispatcher");
    loop();
    require(lan::receive(lanReply) && lanReply.bytes[10] == uint8_t(protocol::Result::Duplicate),
            "the observer cannot consume or reset the editing phone's request IDs");

    protocol::Request keepMode{{protocol::version, uint8_t(protocol::Operation::SetMode), 17, 0, 0, 0, 6}, 16};
    std::copy_n(editSettings.bytes.begin() + 11, 5, keepMode.bytes.begin() + 10);
    keepMode.bytes[15] = 1;
    require(lan::submit(17, keepMode), "the first phone can submit the revision it read before the second phone polled");
    loop();
    require(lan::receive(lanReply) && !lanReply.bytes[10], "passive reads do not invalidate a pending revision-bound edit");

    const protocol::Request writeTea{{protocol::version, uint8_t(protocol::Operation::SetTea), 17, 0, 0, 0, 7, 0, 0, 0, 12, 3}, 14};
    const auto oldTea = machineSettings.tea.duration();
    auto observerWrite = writeTea;
    observerWrite.bytes[2] = 0;
    require(lan::submit(17, observerWrite), "the machine loop checks authorization to write from the request token");
    loop();
    require(lan::receive(lanReply) && lanReply.bytes[10] == uint8_t(protocol::Result::Invalid) &&
                machineSettings.tea.duration() == oldTea,
            "a token-zero write cannot change a setting even with an editing session open");
    require(lan::submit(17, writeTea), "the authenticated LAN write enters the machine handoff");
    lan::enableCommands(false);
    loop();
    require(!lan::receive(lanReply) && machineSettings.tea.duration() == oldTea,
            "Wi-Fi teardown discards an unclaimed write");
    lan::enableCommands(true);
    loop();
    require(!lan::receive(lanReply) && machineSettings.tea.duration() == oldTea,
            "restarting HTTPS leaves the machine idle until a new request arrives");
    require(lan::submit(18, writeTea), "an old envelope can arrive after reopening the LAN session");
    loop();
    require(lan::receive(lanReply) && lanReply.bytes[10] == uint8_t(protocol::Result::Stale) &&
                machineSettings.tea.duration() == oldTea,
            "the old envelope cannot mutate settings in the new session");
    auto freshWrite = writeTea;
    freshWrite.bytes[2] = 18;
    freshWrite.bytes[6] = 1;
    require(lan::submit(18, freshWrite), "a new LAN session starts its IDs over");
    static bool claimed;
    claimed = false;
    testBeforeFlashCommit = [](const char *key) {
        if (std::string_view(key) != "T_M")
            return;
        claimed = true;
        const protocol::Request next;
        lan::dropPending(); // HTTP times out just before the machine commits the setting.
        require(!lan::submit(18, next), "a timed-out write still owns the slot while claimed");
    };
    loop();
    testBeforeFlashCommit = nullptr;
    require(claimed && machineSettings.tea.duration() == 780 && testStorage.at("T_M") == 780,
            "the real shared dispatcher persists a claimed LAN write even if HTTP timed out");
    auto nextRead = readSettings;
    nextRead.bytes[2] = 18;
    nextRead.bytes[6] = 2;
    require(lan::submit(18, nextRead) && !lan::receive(lanReply), "the next request cannot pick up the timed-out reply");
    loop();
    require(lan::receive(lanReply) && lanReply.size > 11 && lanReply.bytes[6] == 2 && !lanReply.bytes[10],
            "the next LAN response is the new request's settings envelope");
    lan::enableCommands(false);
}

void checkIdleEditsAndOta(MachineSettings &reboot, protocol::Reply &lanReply)
{
    reboot.setup();
    require(machineSettings.cleaning.settings().cycles == 255 && reboot.cleaning.settings().cycles == 255,
            "the HA cycle edit reaches RAM and flash without truncation when idle");
    machineRequest = doseTargets(machineSettings.dose, {10, 20, 30, 40});
    loop();
    require(commandResult() == Result::Ok && storedDoses(10, 20, 30, 40) &&
                published().targets[0] == 10,
            "the idle loop must save and publish BLE dose changes");
    networkCommand = {network::Command::Kind::Dose, 3, 77};
    loop();
    require(storedDoses(10, 20, 30, 77) &&
                published().targets[3] == 77,
            "the idle loop must apply a Home Assistant dose change");
    sendCommands({{Kind::Target, 1, 150}});
    require(published().mode == DoseMode::Volumetric && storedDoses(10, 20, 30, 77),
            "the idle Home Assistant weight edit cannot select a mode or change pulse targets");

    updating = true;
    teach(1);
    loop();
    require(commandResult() == Result::Busy && !state.programming.busy(), "OTA rejects a new program");
    require(!scaleWanted && networkPaused, "BLE OTA takes the radio from the scale and the network");
    bleUpdate = false;
    lan::enableCommands(true);
    machineRequest = {{protocol::version, uint8_t(protocol::Operation::SetTea), 29, 0, 0, 0, 1, 0, 0, 0, 12, 3}, 14};
    require(lan::submit(29, machineRequest), "LAN can deliver a command during direct OTA");
    loop();
    require(commandsBusy && !scaleWanted && !networkPaused, "direct OTA locks operations and settings without pausing the network");
    require(lan::receive(lanReply) && lanReply.bytes[10] == uint8_t(protocol::Result::Busy) &&
                lanReply.bytes == machineReply.bytes,
            "the same write returns Busy over authorized LAN and BLE sessions during direct OTA");
    machineRequest = {{protocol::version, uint8_t(protocol::Operation::Health), 29, 0, 0, 0, 2}, 10};
    require(lan::submit(29, machineRequest), "LAN can submit a health read during direct OTA");
    loop();
    require(lan::receive(lanReply) && lanReply.size > 11 && lanReply.bytes[10] == uint8_t(protocol::Result::Ok) &&
                lanReply.bytes == machineReply.bytes,
            "read-only health remains available over both transports during direct OTA");
    lan::enableCommands(false);
    updating = false;
    bleUpdate = true;
    teach(1);
    lan::enableCommands(true);
    require(lan::submit(41, doseTargets(machineSettings.dose, {51, 52, 53, 54})), "queue a competing LAN edit");
    loop();
    require(dosesBusy && !commandsBusy && commandResult() == Result::Ok && lan::receive(lanReply) &&
                lanReply.bytes[protocol::headerSize] == uint8_t(Result::Busy) && storedDoses(10, 20, 30, 77),
            "an Open in the same pass immediately blocks the four-dose write");
    lan::enableCommands(false);
    teach(2, 180);
    loop();
    require(scaleWanted && matches(radioIdentity, bootScale) && !networkPaused && published().activity.teaching == scale::Program::Armed,
            "an open session uses the boot assignment, and the network resumes after OTA");
    teach(0);
    loop();
    loop();
    require(!scaleWanted, "volumetric mode releases the scale after the session is canceled");
}

void checkScaleAssignmentRecovery(PreferenceHelper &rebootStore, MachineSettings &reboot)
{
    auto &control = machineSettings.scale;
    require(machineSettings.dose.setMode(DoseMode::BrewByWeight, false) == CommandResult::Ok, "change the mode internally");
    machineRequest = doseTargets(machineSettings.dose, {100, 110, 120, 130});
    loop();
    require(scaleWanted && !networkPaused, "a migrated or confirmed weight mode keeps the scale available");
    auto invalid = replacementScale;
    invalid.addressType = 4;
    require(control.setScaleAssignments(invalid, std::nullopt, false, rebootStore) == CommandResult::Invalid, "unknown address types cannot replace the assignment");
    invalid = replacementScale;
    invalid.driver = static_cast<scale::Driver>(255);
    require(control.setScaleAssignments(invalid, std::nullopt, false, rebootStore) == CommandResult::Invalid, "unknown drivers cannot replace the assignment");
    invalid = replacementScale;
    invalid.address = {};
    require(control.setScaleAssignments(invalid, std::nullopt, false, rebootStore) == CommandResult::Invalid, "zero is not an assignable BLE address");
    const auto writes = testBlobWrites;
    require(control.setScaleAssignments(bootScale, std::nullopt, false, rebootStore) == CommandResult::Ok, "an identical assignment succeeds as a no-op");
    require(testBlobWrites == writes, "an identical assignment does not write flash");
    loop();
    require(scaleWanted, "an identical assignment does not reconnect");
    require(control.search(true) == CommandResult::Busy && !scaleSearching, "active water or OTA blocks a scale search");
    require(control.search(false) == CommandResult::Ok && scaleSearching, "an idle machine can search for scales");
    loop();
    require(scaleSearching && !scaleWanted, "a search disconnects the paired scale so that it advertises");
    testMillis += scale::searchLeaseMs - 100;
    require(control.search(false) == CommandResult::Ok, "another request extends the search");
    testMillis += scale::searchLeaseMs - 100;
    loop();
    require(scaleSearching && !scaleWanted, "the search lasts until its latest request expires");
    testMillis += 100;
    loop();
    require(!scaleSearching && scaleWanted, "an abandoned search ends and the paired scale reconnects");
    require(control.search(false) == CommandResult::Ok, "search again");
    updating = true;
    loop();
    require(!scaleSearching && !scaleWanted, "a firmware update takes the radio from a search");
    updating = false;
    loop();
    require(scaleWanted, "the paired scale returns after the update");
    auto changed = bootScale;
    changed.addressType = 1;
    require(control.setScaleAssignments(changed, std::nullopt, true, rebootStore) == CommandResult::Busy, "the same bytes with a different address type are a change");
    changed = bootScale;
    changed.driver = scale::Driver::Bookoo;
    require(control.setScaleAssignments(changed, std::nullopt, true, rebootStore) == CommandResult::Busy, "a different driver for the same peer is a change");
    require(control.setScaleAssignments(replacementScale, std::nullopt, true, rebootStore) == CommandResult::Busy, "active water or OTA blocks reassignment");
    require(machineSettings.programming.claim(ProgrammingTarget::TEA), "reserve programming while testing reassignment");
    require(control.setScaleAssignments(replacementScale, std::nullopt, false, rebootStore) == CommandResult::Busy, "a programming reservation blocks reassignment");
    machineSettings.programming.release(ProgrammingTarget::TEA);
    for (bool failOpen : {true, false})
    {
        testFailOpen = failOpen;
        testFailWriteKey = "SCALE_ID";
        require(control.setScaleAssignments(replacementScale, std::nullopt, false, rebootStore) == CommandResult::StorageError, "a failed NVS save cannot activate a replacement");
        testFailOpen = false;
        testFailWriteKey.clear();
        loop();
        require(scaleWanted && matches(radioIdentity, bootScale) && matches(control.scaleIdentity(), bootScale),
                "the last saved assignment survives a failed write");
    }
    require(control.search(false) == CommandResult::Ok, "search for a replacement");
    const uint32_t handoffAt = millis();
    require(control.setScaleAssignments(replacementScale, std::nullopt, false, rebootStore) == CommandResult::Ok, "explicit reassignment saves the new identity");
    require(!scaleSearching, "pairing ends the search");
    scaleClosingPolls = 4;
    scaleSample = {scale::Link::Ready, 194, millis()};
    const auto handoffErrors = [&] { return journal.entries().totals[unsigned(Code::ScaleHandoffTimeout)].count; };
    const auto beforeHandoff = handoffErrors();
    for (uint32_t elapsed : {0u, 9990u, 10000u, 12000u})
    {
        testMillis = handoffAt + elapsed;
        sampleDetails = true;
        loop();
        require(!scaleWanted && matches(radioIdentity, bootScale) && published().activity.groups[0].link != scale::Link::Ready,
                "the old peer stays disabled while its connection closes");
        require(details.groupScales[0].link == scale::Link::Off, "HA hides the outgoing peer during handoff");
        require(control.forGroup(1).liveWeight(millis()) == shots::unknownWeight, "live shots also reject the outgoing peer's weight");
        require(handoffErrors() == (elapsed >= 10000 ? beforeHandoff + 1 : beforeHandoff),
                "diagnose a stuck handoff once at ten seconds");
    }
    loop();
    require(!scaleWanted && matches(radioIdentity, replacementScale) && !journal.activeContexts(Code::ScaleHandoffTimeout),
            "retry installs the replacement with polling still disabled and clears the fault");
    loop();
    require(scaleWanted && published().activity.groups[0].link == scale::Link::Scanning, "resuming starts fresh, with no old reading");
    reboot.setup();
    require(matches(reboot.scale.scaleIdentity(), replacementScale), "a new controller loads the replacement from flash");

    const auto savedIdentity = testBlobs.at("SCALE_ID");
    require(control.clearScaleAssignments(true, rebootStore) == CommandResult::Busy, "active water or OTA blocks removing the scale");
    testFailWriteKey = "SCALE_ID";
    require(control.clearScaleAssignments(false, rebootStore) == CommandResult::StorageError && matches(control.scaleIdentity(), replacementScale),
            "a failed removal keeps the scale");
    testFailWriteKey.clear();
    testFailOpen = true;
    require(control.clearScaleAssignments(false, rebootStore) == CommandResult::StorageError, "removal needs open storage");
    testFailOpen = false;
    require(control.clearScaleAssignments(false, rebootStore) == CommandResult::Ok && !control.scaleIdentity() && !testBlobs.count("SCALE_ID"),
            "removing the scale clears it from flash");
    loop();
    loop();
    require(!scaleWanted && !radioIdentity, "the machine lets go of a removed scale");
    require(control.clearScaleAssignments(true, rebootStore) == CommandResult::Ok, "without a scale there is nothing to remove");
    require(control.setScaleAssignments(replacementScale, std::nullopt, false, rebootStore) == CommandResult::Ok, "pair the scale again");
    loop();
    loop();
    require(scaleWanted && matches(radioIdentity, replacementScale), "a scale paired after a removal connects");
    constexpr auto scaleContext = uint32_t{1} << unsigned(diagnostics::Setting::Scale);
    for (int fault : {-2, -1, 0, 7, 8})
    {
        journal.condition(Code::SettingsUnreadable, uint8_t(diagnostics::Setting::Scale), false);
        journal.clear();
        testBlobs["SCALE_ID"] = savedIdentity;
        if (fault == -2)
        {
            testBlobs.erase("SCALE_ID");
            testStorage.erase("SCALE_ID");
        }
        else if (fault == -1)
            testBlobs["SCALE_ID"].pop_back();
        else
            testBlobs["SCALE_ID"][fault] = 99;
        MachineSettings unassigned(rebootStore);
        unassigned.setup();
        require(unassigned.dose.settings().mode == DoseMode::BrewByWeight && !unassigned.scale.scaleIdentity(),
                "a missing, truncated or unsupported assignment does not change the dose mode or select a scale");
        unassigned.scale.poll(unassigned.scaleEnabled());
        require(!scaleWanted, "there is no radio fallback in Brew mode without a saved identity");
        const auto &log = journal.entries();
        require(fault == -2 ? log.size == 0 : log.size == 1 && log.events[0].code == Code::SettingsUnreadable &&
                    log.events[0].context == uint8_t(diagnostics::Setting::Scale),
                "a missing identity is normal, but a corrupt record journals a scale settings fault");
        if (fault == 7)
            require(unassigned.scale.clearScaleAssignments(false, rebootStore) == CommandResult::Ok && !testBlobs.count("SCALE_ID") &&
                        !(journal.activeContexts(Code::SettingsUnreadable) & scaleContext),
                    "removing the scale also discards a corrupt identity and clears the fault");
        if (fault == 8)
            require(unassigned.scale.setScaleAssignments(replacementScale, std::nullopt, false, rebootStore) == CommandResult::Ok &&
                        !(journal.activeContexts(Code::SettingsUnreadable) & scaleContext),
                    "an explicit assignment replaces the corrupt identity and clears the fault");
        testStorage["SCALE_ID"] = savedIdentity.size();
    }
    testBlobs["SCALE_ID"] = savedIdentity;
    for (bool bootFailure : {true, false})
    {
        journal.clear();
        MachineSettings retry(rebootStore);
        const uint32_t attemptedAt = millis();
        testFailOpen = true;
        if (bootFailure)
            retry.setup();
        else
            retry.scale.loadSelection(rebootStore);
        testFailOpen = false;
        require(!retry.scale.scaleIdentity() && (journal.activeContexts(Code::SettingsUnreadable) & scaleContext),
                "an unavailable NVS handle is diagnosed, not treated as an absent assignment");
        require(retry.scale.setScaleAssignments(replacementScale, std::nullopt, false, rebootStore) == CommandResult::StorageError &&
                    testBlobs.at("SCALE_ID") == savedIdentity,
                "an assignment cannot discard an unseen saved selection even after the store opens again");
        require(retry.scale.clearScaleAssignments(false, rebootStore) == CommandResult::StorageError &&
                    testBlobs.at("SCALE_ID") == savedIdentity,
                "a removal is not confirmed while a saved selection is still unseen");
        ButtonEvent retryButtons{};
        State retryState{retry.programming};
        ShotHistory retryHistory;
        StateHandler retryHandler(retryState, retryButtons, retry, retryHistory);
        BoilerStateHandler boiler(retryState);
        const auto previousProbe = testProbe;
        testProbe = 3000;
        boiler.handleState(attemptedAt + 4950);
        testMillis = attemptedAt + 4999;
        retryHandler.persist(rebootStore);
        require(!retry.scale.scaleIdentity(), "the NVS retry waits for its interval");
        testMillis += 1;
        boiler.handleState(millis());
        require(retryState.outputs().fill, "a dry probe starts filling at the retry deadline");
        retryHandler.persist(rebootStore);
        require(!retry.scale.scaleIdentity(), "the scale record is not retried while water is running");
        testProbe = 0;
        for (int i = 0; i < 2; ++i)
        {
            testMillis += 2100;
            boiler.handleState(millis());
            testMillis += 50;
            boiler.handleState(millis());
        }
        testProbe = previousProbe;
        require(!retryState.outputs().fill, "a wet probe ends the fill");
        retryHandler.persist(rebootStore);
        require(matches(retry.scale.scaleIdentity(), replacementScale) && !(journal.activeContexts(Code::SettingsUnreadable) & scaleContext),
                "idle recovery loads the original assignment and clears its active storage fault");
    }
}

void checkWeightDosingAndCalibration(PreferenceHelper &rebootStore)
{
    auto &control = machineSettings.scale;
    updating = true;
    loop();
    require(!scaleWanted && networkPaused, "OTA takes the radio from an enabled scale");
    updating = false;
    for (int i = 0; i < 3; ++i)
        loop(); // The panel needs a debounced release after OTA.
    const auto weigh = [](int tenths, uint32_t tare = 0) {
        scaleSample = {scale::Link::Ready, tenths, testMillis, tare};
        loop();
    };
    weigh(1250);
    panelKeys[0][0] = true;
    for (int i = 0; i < 3; ++i)
        weigh(1250);
    releasePanel();
    for (int i = 0; i < 3; ++i)
        weigh(1250);
    const auto tare = machineSettings.scale.forGroup(1).tareRequest();
    require(tare && !state.groupOne.open(), "a weight dose tares the scale before water flows");
    require(control.setScaleAssignments(bootScale, std::nullopt, false, rebootStore) == CommandResult::Busy, "a tare keeps its original assignment");
    for (int i = 0; i < 12; ++i)
        weigh(0, tare);
    require(state.groupOne.open(), "a stable zero opens the valve");
    const auto shotsBefore = shots::newest(shotHistory.entries());
    testMillis += shots::minimumMs;
    weigh(100, tare);
    require(!state.groupOne.open() && shots::newest(shotHistory.entries()) == shotsBefore,
            "the valve closes at the target, but the shot waits for the drip");
    require(control.setScaleAssignments(bootScale, std::nullopt, false, rebootStore) == CommandResult::Busy, "a pending weight result keeps its original assignment");
    weigh(101, tare);
    testMillis += 1500;
    weigh(101, tare);
    const auto &weighed = shotHistory.entries().records[(shotsBefore + 1) % shots::capacity];
    require(shots::newest(shotHistory.entries()) == shotsBefore + 1 && weighed.flags == shots::ByWeight &&
                weighed.weight == 101,
            "the settled weight completes the shot record");

    calibrationTransitions();
    tareTransitions();
    weightRecovery();
    dualWeightShots(rebootStore, bootScale, replacementScale);
    sharedScaleLiveWeights();
    if constexpr (groupCount == 1)
    {
        require(machineSettings.dose.setMode(DoseMode::Timed, false) == CommandResult::Ok, "switch to Timed for live weight boundaries");
        timedLiveWeights();
    }
    require(machineSettings.dose.setMode(DoseMode::Volumetric, false) == CommandResult::Ok, "confirm return to volumetric mode");
    require(machineSettings.dose.setTarget(Preset(0), DoseMode::Volumetric, 10, false) == CommandResult::Ok, "reprogram the diagnostic dose after the mode change");
    learningRecovery();
    cancelLearningPour();
    testRssi = 0; // The Wi-Fi adapter is offline and contributes no commands.
    networkFault = true;
    weigh(1250);
    for (uint32_t beforeExpiry : {10u, 0u, 50u})
    {
        // Only the S27 can still have a pending Continuous event after the press has debounced.
        if (beforeExpiry == 50 && machineConfig.backflushChord != BackflushChord::FirstDoseAndStop)
            continue;
        calibrate(1, 1);
        const uint32_t armedAt = testMillis;
        weigh(1250);
        require(published().activity.calibration == uint8_t(doses::Calibration::Armed), "BLE arms group one calibration");
        if (beforeExpiry)
            testMillis = armedAt + scale::sessionTimeoutMs - beforeExpiry;
        else
            calibrate(0, 1);
        panelKeys[0][stopKey] = true;
        weigh(1250);
        if (beforeExpiry == 50)
        {
            weigh(1250);
            weigh(1250); // The S27 is now waiting to decide whether this is a backflush chord.
            releasePanel(); // The debounced release would replay the pending press on the expiry scan.
        }
        for (int i = 0; i < 25; ++i)
        {
            weigh(1250);
            require(testPins[4] == outputOff && testPins[5] == outputOff,
                    "an expired or canceled calibration press must not start an unbounded pour");
        }
        releasePanel();
        for (int i = 0; i < 3; ++i)
            weigh(1250);
        panelKeys[0][stopKey] = true;
        for (int i = 0; i < 20; ++i)
            weigh(1250);
        require(testPins[4] == outputOn && testPins[5] == outputOn,
                "a fresh Continuous press still opens the valve and starts the pump offline");
        releasePanel();
        for (int i = 0; i < 3; ++i)
            weigh(1250);
        panelKeys[0][stopKey] = true;
        for (int i = 0; i < 3; ++i)
            weigh(1250);
        require(testPins[4] == outputOff && testPins[5] == outputOff, "Continuous still stops the valve and pump offline");
        releasePanel();
        for (int i = 0; i < 3; ++i)
            weigh(1250);
    }
    networkFault = false;

    calibrate(1, 1);
    weigh(0);
    panelKeys[0][stopKey] = true;
    for (int i = 0; i < 20; ++i)
        weigh(0);
    const auto calibrationTare = machineSettings.scale.forGroup(1).tareRequest();
    require(calibrationTare && testPins[4] == outputOff, "even a pre-tared calibration needs a fresh tare before pouring");
    releasePanel();
    for (int i = 0; i < 12; ++i)
        weigh(0, calibrationTare);
    require(testPins[4] == outputOn, "stable zero starts the calibration pour");
    panelKeys[0][stopKey] = true;
    for (int i = 0; i < 3; ++i)
        weigh(1, calibrationTare);
    require(testPins[4] == outputOff && testPins[5] == outputOff, "Stop still cancels an active calibration");
}

void checkRunningDiagnostics(PreferenceHelper &bootStore, diagnostics::Journal &previous)
{
    const auto &diagnosticsLog = journal.entries();
    journal.clear();
    networkFault = true;
    lanFault = true;
    loop();
    loop();
    require(diagnosticsLog.size == 2 && diagnosticsLog.events[0].code == Code::SettingsUnreadable &&
                diagnosticsLog.events[0].context == uint8_t(diagnostics::Setting::Network) &&
                diagnosticsLog.events[1].code == Code::SettingsUnreadable &&
                diagnosticsLog.events[1].context == uint8_t(diagnostics::Setting::LanIdentity),
            "the machine loop journals sustained network and LAN identity faults once and separately");
    networkFault = false;
    lanFault = false;
    testRssi = -61;
    const auto connected = diagnostics::health(stateHandler);
    testRssi = 0;
    require(connected.wifiRssi == -61 && connected.uptimeSeconds == uint32_t(esp_timer_get_time() / 1000000) &&
                connected.flow[0].count >= 3 &&
                (connected.flow[1].count >= 3) == bool(GROUP_TWO_ACTIVE), "health reports radio strength and installed meters");

    testFailOpen = true;
    require(diagnostics::health(stateHandler).storageStatsAvailable, "health keeps cached partition statistics between idle samples");
    testMillis += 60000;
    require(!diagnostics::health(stateHandler).storageStatsAvailable, "unavailable NVS statistics are distinct from an empty partition");
    testFailOpen = false;
    releasePanel();
    updateWorkMs = 7;
    loop();
    updateWorkMs = 0;
    require(diagnostics::health(stateHandler).loopWorkUs == 7000, "health times work before the fixed 10 ms delay");
    for (int i = 0; i < 5; ++i)
        loop();
    require(diagnostics::health(stateHandler).maxLoopWorkUs == 7000, "health retains the worst loop work time");

    panelKeys[0][0] = true;
    for (int i = 0; i < 20; ++i) // Includes the S27's 150 ms backflush chord window.
        loop();
    require(state.groupOne.open(), "diagnostic scenario starts a volumetric dose from the panel");
    const auto durable = testBlobs.at("DIAG");
    releasePanel();
    testInterrupts[16].callback(testInterrupts[16].context);
    testMillis += machineConfig.noPulseLimitMs;
    loop();
    loop();
    const auto &stalled = diagnosticsLog.events[diagnosticsLog.size - 1];
    require(state.groupOne.open() && published().machine.one.noFlow, "the no-flow warning leaves the valve open");
    require(stalled.code == Code::NoFlow && stalled.context == 1 && stalled.measurement == 1 &&
                diagnosticsLog.totals[unsigned(Code::NoFlow)].count == 1, "real no-flow warning records once with the pulse count");
    require(testBlobs.at("DIAG") == durable, "the no-flow warning stays in RAM while dispensing");
    panelKeys[0][stopKey] = true;
    for (int i = 0; i < 5; ++i)
        loop();
    releasePanel();
    testMillis += 60000;
    loop();
    require(!state.groupOne.open() && !journal.activeContexts(Code::NoFlow) && testBlobs.at("DIAG") != durable,
            "STOP clears the condition and idle loops persist the event after the write interval");

    testProbe = 3000;
    testMillis += 2100;
    loop();
    testMillis += 50;
    loop();
    require(state.outputs().fill, "dry probe starts filling");
    testMillis += 120000;
    loop();
    loop();
    const auto &fill = diagnosticsLog.events[diagnosticsLog.size - 1];
    require(state.outputs().fill && published().machine.boilerFillWarning && fill.code == Code::BoilerFill &&
                fill.measurement == 3000 && diagnosticsLog.totals[unsigned(Code::BoilerFill)].count == 1,
            "real prolonged fill records one warning without stopping water");
    previous.begin(bootStore, ESP_RST_POWERON, "readback");
    require(!previous.entries().totals[unsigned(Code::BoilerFill)].count,
            "a restart during a stuck fill loses the uncommitted warning");
    journal.clear();
    loop();
    require(published().machine.boilerFillWarning && journal.activeContexts(Code::BoilerFill) && !diagnosticsLog.size,
            "clearing history while filling does not hide its active warning or add another occurrence");

    for (const auto &sessionAndId : {std::array<uint8_t, 2>{23, 1}, {23, 2}, {196, 1}})
    {
        const auto [session, id] = sessionAndId;
        machineRequest = {{protocol::version, uint8_t(protocol::Operation::Health), session, 0, 0, 0, id}, 10};
        loop();
        require(machineReply.size > 11 && machineReply.bytes[2] == session && !machineReply.bytes[10],
                "the loop services health queries while busy and starts request IDs over on reconnect");
    }
    testProbe = 0;
    for (int pass = 0; pass < 2; ++pass)
    {
        testMillis += 2100;
        loop();
        testMillis += 50;
        loop();
    }
}

void checkDetailsStorage(PreferenceHelper &bootStore)
{
    homeAssistantDetails(bootStore);

    const auto savedCleaning = testBlobs.at("CLEANING");
    const auto previousCycles = machineSettings.cleaning.settings().cycles;
    networkCommand = {network::Command::Kind::Cleaning, 2, 29};
    testFailOpen = true;
    sampleDetails = true;
    loop();
    testFailOpen = false;
    require(details.cleaningStorage == RecordState::Unavailable &&
                testBlobs.at("CLEANING") == savedCleaning,
            "an unsuccessful save removes confirmed HA readback without changing the record");
    testMillis += 5000;
    loop();
    require(machineSettings.cleaning.settings().cycles == previousCycles && previousCycles,
            "the live HA count returns after idle storage recovery");
}
} // namespace

void testFirmwareBoot()
{
    // Keep the panel hook and simulated machine state across all phases.
    RestoreReadHook restore;
    PreferenceHelper bootStore;
    diagnostics::Journal previous;
    checkBootAndHardware(bootStore, previous);
    checkProbeAndOtaReadiness();
    checkPanelDebounceAndBusyEdits();
    if constexpr (machineConfig.hasFlowMeters)
    {
        checkVolumetricShotCompletion();
        protocol::Reply lanReply;
        checkSharedCommandSessions(lanReply);
        PreferenceHelper rebootStore;
        MachineSettings reboot{rebootStore};
        checkIdleEditsAndOta(reboot, lanReply);
        checkScaleAssignmentRecovery(rebootStore, reboot);
        checkWeightDosingAndCalibration(rebootStore);
    }
    else
    {
        loop();
        require(state.groupOne.open(), "disabled flowmeters must not stop the physical dose automatically");
    }
    checkRunningDiagnostics(bootStore, previous);
    checkDetailsStorage(bootStore);
}

namespace
{
void scans(unsigned count)
{
    while (count--) loop();
}

protocol::Request acceptanceRequest(protocol::Operation op, uint8_t token, uint8_t id)
{
    return {{protocol::version, uint8_t(op), token, 0, 0, 0, id}, protocol::headerSize};
}

void offlinePanelControls()
{
    const auto key = [](unsigned button) {
        panelKeys[0][button] = true;
        scans(20); // Includes the S27 chord window.
        releasePanel();
        scans(3);
    };
    bleLine.clear();
    key(1);
    require(!testPins[4] && !testPins[5] && bleLine.find("[NOTICE]") != std::string::npos &&
                bleLine.find("dose 2 is unset") != std::string::npos,
            "the unprogrammed button emits a Notice without opening water offline");
    key(0);
    require(testPins[4] && testPins[5], "a saved preset starts without a phone or network");
    for (int i = 0; i < 6; ++i)
        testInterrupts[16].callback(testInterrupts[16].context);
    loop();
    require(testPins[4], "the preset is still open one pulse short");
    testInterrupts[16].callback(testInterrupts[16].context);
    loop();
    require(!testPins[4] && !testPins[5], "the saved preset reaches its target offline");

    panelTea = true;
    uint32_t teaOpened = 0;
    for (int i = 0; i < 3 && !testPins[15]; ++i)
    {
        teaOpened = testMillis;
        loop();
    }
    require(testPins[15] && !testPins[5], "the saved Tea preset opens only the tea valve offline");
    releasePanel();
    scans(3);
    require(testPins[15], "releasing the Tea key does not stop the preset");
    testMillis = teaOpened + 616;
    loop();
    require(testPins[15], "Tea is still open one millisecond before its saved duration");
    testMillis = teaOpened + 617;
    loop();
    require(!testPins[15], "Tea closes at its saved duration offline");

    panelKeys[0][0] = true;
    panelKeys[0][machineConfig.backflushChord == BackflushChord::FirstDoseAndStop ? stopKey : 3] = true;
    scans(3);
    require(state.groupOne.washing() && testPins[4] && testPins[5], "the physical backflush chord starts offline");
    releasePanel();
    scans(3);
    testMillis += 10000;
    loop();
    require(state.groupOne.washing() && !testPins[4], "backflush goes into its pause offline");
    key(stopKey);
    require(!state.groupOne.washing() && !testPins[4] && !testPins[5], "STOP cancels backflush even in its pause offline");
}

void trafficDuringStop()
{
    using protocol::Operation;
    using protocol::Result;
    testRssi = -52;
    if constexpr (!GROUP_TWO_ACTIVE)
    {
        testProbe = 3000;
        testMillis += 2100;
        scans(8);
        require(testPins[18] && testPins[5], "the S27 has independent boiler demand during traffic");
    }
    for (auto &group : panelKeys) group[0] = true;
    scans(20);
    releasePanel();
    testMillis += machineConfig.noPulseLimitMs;
    scans(3);
    require(testPins[4] && testPins[5] && published().machine.one.noFlow && bool(testPins[2]) == bool(GROUP_TWO_ACTIVE),
            "presets keep pouring despite missing pulses; the M29 can pour from both groups");

    lan::enableCommands(true);
    auto cleaning = [](uint8_t token, uint8_t id, uint8_t cycles) {
        auto request = acceptanceRequest(Operation::SetCleaning, token, id);
        request.bytes[10] = 4;
        request.bytes[19] = cycles;
        request.size += 17;
        return request;
    };
    auto queueWrites = [&](uint8_t id) {
        machineRequest = cleaning(61, id, 217);
        require(lan::submit(62, cleaning(62, id, 183)), "the LAN write enters its own mailbox");
        // Exercise HA parsing and dispatch after the MQTT ingress boundary.
        networkCommand = acceptanceCleaningCommand();
        require(networkCommand.kind == network::Command::Kind::Cleaning, "HA parses the cycle change");
        sampleDetails = true;
    };
    protocol::Reply reply;
    auto writesRejected = [&] {
        require(busyAtDequeue && details.teaMs == 617 && details.settings.cycles == 3 &&
                    machineReply.size == 11 &&
                    machineReply.bytes[10] == uint8_t(Result::Busy) && lan::receive(reply) &&
                    reply.bytes[10] == uint8_t(Result::Busy),
                "BLE, LAN and HA cycle writes cannot change settings on the STOP pass");
    };
    panelKeys[0][stopKey] = true;
    scans(2);
    require(testPins[4], "the contact has not debounced yet");
    queueWrites(1);
    loop();
    require(!testPins[4] && testPins[5] && !published().machine.one.noFlow &&
                (GROUP_TWO_ACTIVE ? testPins[2] && published().machine.two.noFlow : bool(testPins[18])),
            "STOP closes only the requested group and clears its warning under traffic");
    writesRejected();

    releasePanel();
    machineRequest = acceptanceRequest(Operation::Settings, 61, 2);
    require(lan::submit(62, cleaning(62, 1, 183)), "the client can deliver the just-rejected envelope again");
    scans(3);
    require(machineReply.size > 11 && machineReply.bytes[10] == uint8_t(Result::Ok),
            "the BLE settings read succeeds while the other demand is active");
    require(lan::receive(reply) && reply.bytes[10] == uint8_t(Result::Duplicate), "busy consumed the LAN request ID");
    if constexpr (!GROUP_TWO_ACTIVE)
    {
        testProbe = 0;
        for (int i = 0; i < 2; ++i)
        {
            testMillis += 2100;
            scans(8);
        }
        require(!testPins[18] && !testPins[5], "the boiler no longer requests the pump");
        panelKeys[0][0] = true;
        scans(20);
        releasePanel();
        testMillis += shots::minimumMs;
        scans(3);
    }
    panelKeys[panelGroups - 1][stopKey] = true;
    scans(2);
    require(testPins[5], "the last group still demands the pump before STOP debounces");
    lanIdentityPending = true;
    queueWrites(3);
    loop();
    require(!testPins[4] && !testPins[2] && !testPins[5] && lanIdentityPending,
            "STOP releases the shared pump before a pending identity write can run");
    writesRejected();
    releasePanel();

    require(lan::submit(62, cleaning(62, 4, 183)), "a fresh write enters the LAN mailbox on the next idle pass");
    loop();
    require(!lanIdentityPending && lan::receive(reply) && reply.bytes[10] == uint8_t(Result::Ok) && machineSettings.cleaning.settings().cycles == 183 &&
                machineSettings.cleaning.settings().pumpMs == 10000 && machineSettings.cleaning.settings().pauseMs == 5000 &&
                machineSettings.cleaning.settings().reminderEvery == 100,
            "the same LAN write succeeds with a fresh ID once idle");
    require(lan::submit(62, cleaning(62, 5, 3)), "restore the original cycle count through the same client");
    loop();
    require(lan::receive(reply) && reply.bytes[10] == uint8_t(Result::Ok), "restore succeeds once idle");
    const auto rejected = cleaning(62, 3, 183);
    require(lan::submit(62, rejected), "the rejected STOP-pass envelope can arrive out of order");
    loop();
    require(lan::receive(reply) && reply.bytes[10] == uint8_t(Result::Stale), "the older ID remains rejected once idle");
    lan::enableCommands(false);
    lan::enableCommands(true);
    require(lan::submit(63, rejected), "the old envelope may reach the new session");
    loop();
    require(lan::receive(reply) && reply.bytes[10] == uint8_t(Result::Stale) &&
                machineSettings.tea.duration() == 617 && machineSettings.cleaning.settings().cycles == 3,
            "replayed and stale commands must not write once the machine becomes idle");
    lan::enableCommands(false);
    testRssi = 0;
}
} // namespace

void testIntegratedAcceptance()
{
    RestoreReadHook restore;
    testDigitalReadHook = readPanelPin;
    testMillis = 1;
    testStorage = {{"T_M", 617}, {"FM_PPL_1", 1234}};
    PreferenceHelper store;
    require(store.writeCleaning({10000, 5000, 3, 100}), "seed the current cleaning record");
    const auto originalCleaning = testBlobs.at("CLEANING");
    require(store.writeDoseSettings({DoseMode::Volumetric, {7, 0, 0, 19}}) == PreferenceHelper::DoseWrite::Saved,
            "seed the current volumetric snapshot");
    const auto oldDoses = testBlobs.at("DOSE_CFG");
    if constexpr (GROUP_TWO_ACTIVE)
        testStorage["FM_PPL_2"] = 2234;
    constexpr char oldNetwork[] = "\1\x5b\7" "Cafe\0wifi-pass\0broker\0bar\0mqtt";
    testNetworkBytes.assign(oldNetwork, sizeof(oldNetwork));
    shots::Record old{};
    old.seq = 7;
    old.group = 1;
    old.pulses = 13;
    old.durationTenths = 60;
    ShotHistory previous;
    previous.load(store);
    old.id = previous.startShot();
    const auto historyNamespace = testBlobs.at("SHOT_NAMESPACE");
    require(store.writeShot(7, shots::encodeStored(old)), "seed a shot with a previously reserved ID");
    const auto oldShot = testBlobs.at("SHOT07");

    shotSlotsWritable = false; // The boot adapter reports an image still on probation.
    setup();
    scans(8);
    const auto &loaded = machineSettings.dose.settings();
    require(updateReady && diagnostics::health(stateHandler).wifiRssi == 0, "the machine reports full-boiler idle readiness to the OTA adapter offline");
    require(loaded.mode == DoseMode::Volumetric && loaded.targets == DoseValues{7, 0, 0, 19} &&
                testBlobs.at("SHOT_NAMESPACE") == historyNamespace && shots::newest(shotHistory.entries()) == 7 &&
                shotHistory.entries().records[7].id == old.id &&
                stateHandler.usageCounters().values().sinceCleaning == std::array<uint64_t, 2>{},
            "the real boot loads partial pulse doses and preserves the history namespace and shot ID");
    require(published().activity.pulsesPerLitre[0] == 1234 &&
                published().activity.pulsesPerLitre[1] == (GROUP_TWO_ACTIVE ? 2234 : 0),
            "the firmware publishes the preserved calibration for each installed group");
    offlinePanelControls();
    trafficDuringStop();

    // The target cannot boot another ESP32 image. Check what the old image can
    // read during probation, then reload the same NVS with fresh new readers.
    const auto packet = PreferenceHelper::readNetwork();
    require(acceptanceLegacyNetwork(packet),
            "the real decoder recognizes the preserved legacy Wi-Fi and MQTT configuration");
    require(testBlobs.at("DOSE_CFG") == oldDoses && !testBlobs.count("SCALE_ID") &&
                testStorage.at("T_M") == 617 && testBlobs.at("CLEANING") == originalCleaning &&
                packet.length == sizeof(oldNetwork) && !memcmp(packet.bytes, oldNetwork, sizeof(oldNetwork)) &&
                testBlobs.at("SHOT07") == oldShot &&
                !testBlobs.count("SHOT08") && !testBlobs.count("SHOT09") && shots::newest(shotHistory.entries()) == 9,
            "probation keeps the old image's data intact while the new shot history advances in RAM");
    MachineSettings reloaded{store};
    reloaded.setup();
    ShotHistory reloadedHistory;
    reloadedHistory.load(store);
    const auto *storedNamespace = reinterpret_cast<const uint8_t *>(historyNamespace.data());
    require(reloaded.dose.settings().targets == DoseValues{7, 0, 0, 19} &&
                !reloaded.scale.scaleIdentity() &&
                reloadedHistory.historyNamespace() == bytes::get<uint64_t>(storedNamespace) &&
                shots::newest(reloadedHistory.entries()) == 7 && reloadedHistory.entries().records[7].id == old.id,
            "fresh readers load the current doses and durable history without seeing unconfirmed RAM shots");
    shotSlotsWritable = true;
    scans(3);
    require(store.open(), "reopen storage to check the stopped shots");
    for (unsigned slot : {8u, 9u})
    {
        const unsigned group = GROUP_TWO_ACTIVE && slot == 9 ? 2 : 1;
        const auto &record = shotHistory.entries().records[slot];
        shots::Record saved{};
        require(record.group == group && record.outcome == uint8_t(shots::Outcome::Stopped) && record.id &&
                    store.readShot(slot, saved) == PreferenceHelper::Read::Loaded && saved.id == record.id &&
                    saved.group == group && saved.outcome == record.outcome,
                "both STOP outcomes persist offline once the adapter reports slots writable");
    }
    store.close();
}

void testWeightUpgradeAcceptance()
{
    RestoreReadHook restore;
    testDigitalReadHook = readPanelPin;
    PreferenceHelper store;
    require(store.writeDoseSettings({DoseMode::BrewByWeight, {360, 0, 0, 221}}) == PreferenceHelper::DoseWrite::Saved,
            "seed the current weight snapshot without assigning a scale");
    setup();
    scans(3);
    const auto &dose = machineSettings.dose.settings();
    require(dose.mode == DoseMode::BrewByWeight && dose.targets == DoseValues{360, 0, 0, 221} &&
                !machineSettings.scale.scaleIdentity(),
            "loading Brew by Weight keeps targets but does not infer a scale assignment");
    ScaleRig rig{1};
    rig.key(0, true, 20);
    rig.key(0, false);
    require(!testPins[4] && !testPins[5] && !requestedTare, "an unassigned scale blocks the stored weight preset");
    rig.key(stopKey, true, 20);
    rig.key(stopKey, false);
    require(testPins[4] && testPins[5], "Continuous remains available without an assigned scale");
    rig.key(stopKey, true);
    rig.key(stopKey, false);
    require(!testPins[4] && !testPins[5], "physical STOP ends Continuous without an assigned scale");

    auto assign = acceptanceRequest(protocol::Operation::SetScale, 61, 1);
    constexpr std::array<uint8_t, 8> primary{6, 5, 4, 3, 2, 1, 0, uint8_t(scale::Driver::Acaia)};
    constexpr std::array<uint8_t, 9> secondary{1, 1, 2, 3, 4, 5, 6, 1, uint8_t(scale::Driver::Bookoo)};
    std::copy(primary.begin(), primary.end(), assign.bytes.begin() + assign.size);
    assign.size += primary.size();
    if constexpr (GROUP_TWO_ACTIVE)
    {
        std::copy(secondary.begin(), secondary.end(), assign.bytes.begin() + assign.size);
        assign.size += secondary.size();
    }
    machineRequest = assign;
    scans(3);
    MachineSettings reloaded{store};
    reloaded.setup();
    require(machineReply.size == 11 && machineReply.bytes[10] == uint8_t(protocol::Result::Ok) &&
                matches(reloaded.scale.scaleIdentity(), {{6, 5, 4, 3, 2, 1}, 0, scale::Driver::Acaia}) &&
                (GROUP_TWO_ACTIVE ? matches(reloaded.scale.secondaryIdentity(), {{1, 2, 3, 4, 5, 6}, 1, scale::Driver::Bookoo})
                                  : !reloaded.scale.secondaryIdentity()),
            "the BLE command assigns scales and the new configuration survives reload");
    rig.pour(0);
    rig.lose();
    testMillis += 91000;
    loop();
    require(testPins[4] && testPins[5], "scale loss has no timeout even with no phone or network");
    rig.key(stopKey, true);
    require(!testPins[4] && !testPins[5], "physical STOP closes water while the scale is still offline");
    rig.key(stopKey, false);
    rig.report(100); // Below cutoff: a resumed shot would stay open and fail the assertion.
    require(!testPins[4] && !testPins[5] && !requestedTare, "a late scale reading cannot reopen the valve after STOP");
}
#else
int main()
{
    testDigitalReadHook = readPanelPin;
    setup();
    firmwareUpdate::advertising();
    for (const uint32_t time : {30000, 30050, 30060})
    {
        testMillis = time;
        loop();
    }
    lan::enableCommands(true);
    fake::onDelay = loop;
    fake::httpLength = 512;
    fake::httpRead = [](char *, int) {
        machineRequest = {{protocol::version, uint8_t(protocol::Operation::SetTea), 29, 0, 0, 0, 1, 0, 0, 0, 12, 3}, 14};
        require(lan::submit(29, machineRequest), "LAN can submit a write during the real direct transfer");
        loop();
        protocol::Reply reply;
        require(fake::updateBegun == 1 && state.updatingFirmware && commandsBusy && !networkPaused &&
                    lan::receive(reply) && reply.bytes[10] == uint8_t(protocol::Result::Busy) && reply.bytes == machineReply.bytes,
                "real direct OTA blocks command writes on both transports without pausing Wi-Fi");
        require(busyAtDequeue && dosesBusy, "direct OTA closes HA command admission before the loop dequeues commands");

        machineRequest = {{protocol::version, uint8_t(protocol::Operation::Health), 29, 0, 0, 0, 2}, 10};
        require(lan::submit(29, machineRequest), "LAN can submit a read during the real direct transfer");
        loop();
        require(lan::receive(reply) && reply.size > 11 && reply.bytes[10] == uint8_t(protocol::Result::Ok) &&
                    reply.bytes == machineReply.bytes, "real direct OTA keeps health available on both transports");
        return -1; // Simulate a dropped connection; no image should be selected.
    };
    require(firmwareUpdate::download("https://releases.example/firmware.bin", 512, {}, nullptr) == ota::Result::Disconnected,
            "the real direct adapter reports interruption");
    loop();
    require(!state.updatingFirmware && !commandsBusy && !fake::updateEnded, "interruption unlocks settings without selecting an image");
}
#endif
