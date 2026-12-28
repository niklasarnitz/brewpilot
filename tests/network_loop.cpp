#include <NimBLEDevice.h>
#include <WiFi.h>
#include <esp_heap_caps.h>
#include <esp_sntp.h>
#include <mqtt_client.h>
#include "domain/CommandResult.h"
#include "protocol/Published.h"
#include "config/SelectedMachine.h"
#include "network/Network.h"
#include "ota/ReleaseService.h"
#include "storage/Diagnostics.h"
#include "storage/PreferenceHelper.h"
#include <ctime>
#include <initializer_list>
#include <limits>
#include <string_view>
#include <vector>

static constexpr std::time_t syncedTime = 1767225600; // 2026-01-01 00:00:00 UTC
static std::time_t wallClock = syncedTime;
std::time_t diagnostics::synchronizedTime() { return wallClock; }
static void clockSyncCallback(timeval *) {}
diagnostics::Journal diagnostics::journal;
static bool nameFault;
void diagnostics::Journal::condition(Code code, uint8_t context, bool present, int32_t)
{
    assert(code == Code::SettingsUnreadable && context == uint8_t(Setting::MachineName));
    nameFault = present;
}

static std::string_view tlsLog;
void appLog(const char *, const char *format, ...)
{
    if (std::string_view(format).substr(0, 4) == "TLS ")
        tlsLog = format;
}
static unsigned releaseCommands;
static bool checkRunning;
static bool updateInstalling;
static releaseService::Publication firmware{"{}", "{}", "ticket"};
void releaseService::poll(bool, bool, ota::AttachTrust) {}
static bool skippedCheck;
void releaseService::skipCheck() { skippedCheck = true; }
bool releaseService::checking() { return checkRunning; }
bool releaseService::installing() { return updateInstalling; }
void releaseService::resetMqtt() {}
void releaseService::mqttInstall(std::string_view ticket)
{
    assert(ticket == "ticket" || ticket.empty());
    ++releaseCommands;
}
releaseService::Publication releaseService::mqttStatus() { return firmware; }
static Published snapshot{};
static bool snapshotReady;
bool latestSnapshot(Published &out) { out = snapshot; return snapshotReady; }
static auto stored = network::encode({1883, "first", "password", "old", "u", "secret"});
static bool failRead;
static bool unavailableRead;
static bool failWrite;
static bool loseWriteAck;
static unsigned writes;
static unsigned storageAccesses;
static std::string savedName = "Saved Café";
static bool failNameWrite;
static bool loseNameWriteAck;
static unsigned nameWrites;
static void checkRenaming(const char *name);
static auto nameRead = PreferenceHelper::Read::Loaded;
PreferenceHelper::Read PreferenceHelper::readMachineName(std::string &name)
{
    name = nameRead == Read::Loaded ? savedName : "";
    return nameRead;
}
bool PreferenceHelper::writeMachineName(std::string_view name)
{
    if (failNameWrite)
        return false;
    ++nameWrites;
    savedName = name;
    return !loseNameWriteAck;
}
network::Packet PreferenceHelper::readNetwork(Read *read)
{
    ++storageAccesses;
    if (read)
    {
        *read = stored.length ? Read::Loaded : Read::Missing;
        if (unavailableRead)
            *read = Read::Unavailable;
        else if (failRead)
            *read = Read::Unreadable;
    }
    return failRead || unavailableRead ? network::Packet{} : stored;
}
static bool failDrop = false;
PreferenceHelper::Read PreferenceHelper::dropNetwork()
{
    ++storageAccesses;
    if (failDrop)
        return Read::Unavailable;
    stored = {};
    return Read::Missing;
}
bool PreferenceHelper::writeNetwork(const network::Packet &packet)
{
    ++storageAccesses;
    if (failWrite)
        return false;
    ++writes;
    stored = packet;
    return !loseWriteAck;
}

namespace
{
struct Finished {};
network::Settings saved;
unsigned applied;
NimBLEService service;

void sendCommandTopic(std::string_view topic, std::string_view value, bool retained = false, bool fragmented = false)
{
    const auto length = int(value.size());
    FakeEvent event{retained, length, length + (fragmented ? 1 : 0), int(topic.size()), topic.data(), value.data()};
    broker.event(nullptr, nullptr, MQTT_EVENT_DATA, &event);
}

void sendSetting(const char *key, const char *value)
{
    sendCommandTopic(std::string("brewpilot/test/") + key + "/set", value);
}

std::string actionPayload(const std::string &key)
{
    const auto &config = broker.discovery.at("homeassistant/button/test/" + key + "/config");
    constexpr std::string_view field = R"("payload_press":")";
    const auto start = config.find(field);
    assert(start != std::string::npos);
    const auto from = start + field.size();
    return config.substr(from, config.find('"', from) - from);
}

void submitPacket(const uint8_t *bytes, size_t length, uint8_t expected)
{
    auto &setting = *service.characteristics.front();
    NimBLEConnInfo connection(1);
    static uint8_t id = 0;
    ++id;
    for (size_t offset = 0; offset < length; offset += 17)
    {
        const auto count = std::min<size_t>(17, length - offset);
        const bool last = offset + count == length;
        uint8_t chunk[20]{1, id, uint8_t((offset / 17) | (last ? 0x80 : 0))};
        memcpy(chunk + 3, bytes + offset, count);
        setting.write(connection, chunk, 3 + count);
    }
    network::processSettings(false);
    const auto status = setting.read(connection);
    assert(status.size() == 4 && status[0] == 1 && status[1] == id && status[2] == expected);
}

void submit(bool wifi, bool mqtt, uint8_t expected, bool sameEndpoint = false)
{
    network::Settings next = sameEndpoint ? network::Settings{1883, "first", "", "old", "u"}
                                          : network::Settings{1883, "new", "", "ha", "u"};
    if (wifi)
        next.wifiPassword[0] = '\xff';
    if (mqtt)
        next.password[0] = '\xff';
    auto packet = network::encode(next);
    packet.bytes[0] = network::plainPacket;
    submitPacket(packet.bytes, packet.length, expected);
}

void testReconfiguration()
{
    using namespace network;
    Command command;
    constexpr uint8_t success = 0;
    constexpr uint8_t storageError = 2;
    sendSetting("cleaning_cycles", "8");
    failRead = failDrop = true;
    submit(true, true, storageError);
    submit(true, false, storageError);
    submit(false, true, storageError);
    assert(!writes && !strcmp(saved.wifiPassword, "password") && !strcmp(saved.password, "secret"));
    NimBLEConnInfo peer(1);
    assert(service.characteristics[1]->read(peer) == std::vector<uint8_t>{0});
    assert(takeCommand(command) && command.value == 8);
    failRead = failDrop = false;
    unavailableRead = true;
    submit(false, false, storageError); // A complete request would replace the known-good but inaccessible record.
    const uint8_t off[]{0};
    submitPacket(off, sizeof(off), storageError);
    assert(!writes && network::settingsUnreadable() && service.characteristics[1]->read(peer) == std::vector<uint8_t>{0});
    unavailableRead = false;
    const auto before = applied;
    fake::now += 5000;
    processSettings(false);
    assert(!settingsUnreadable() && applied == before); // The running connection already has these settings.
    submit(true, false, 3);
    submit(false, true, 3);
    assert(!writes && !strcmp(saved.ssid, "first") && !strcmp(saved.host, "old"));
    sendSetting("scale_mode", "Volumetric");
    sendSetting("cleaning_cycles", "7");
    // Save while another command is halfway through enqueueing on the old client.
    beforeSend = [] { submit(true, true, success, true); };
    sendSetting("cleaning_cycles", "9");
    beforeSend = nullptr;
    assert(writes == 1 && !strcmp(saved.wifiPassword, "password") && !strcmp(saved.password, "secret"));
    setCommandAccess(CommandAccess::Free);
    assert(!takeCommand(command));
    sendSetting("scale_mode", "Volumetric");
    sendSetting("cleaning_cycles", "8");
    assert(!takeCommand(command));
}

void testCommandBurst()
{
    using namespace network;
    Command command;
    setCommandAccess(CommandAccess::Free);
    broker.event(nullptr, nullptr, MQTT_EVENT_ANY, nullptr);
    sendCommandTopic("brewpilot/test/cleaning_cycles/set", "255", true);
    sendCommandTopic("brewpilot/test/cleaning_cycles/set", "255", false, true);
    sendCommandTopic("brewpilot/test/cleaning_cycles/state", "255");
    sendSetting("cleaning_cycles", "256");
    sendSetting("backflush", "8"); // Retired command is ignored even when idle.
    for (auto key : {"reset_usage", "reset_usage_fills", "reset_usage_group1", "reset_usage_group1_pulses",
                     "reset_group1_cleaning", "clear_diagnostics"})
        sendCommandTopic(std::string("brewpilot/test/") + key + "/set", "PRESS", true);
    sendSetting("group1_backflush", "PRESS");
    assert(!takeCommand(command));
    const auto reset = actionPayload("reset_usage_group1_pulses");
    auto malformed = reset;
    malformed[32] = '/';
    sendSetting("reset_usage_group1_pulses", malformed.c_str());
    sendCommandTopic("brewpilot/test/reset_usage_group1_pulses/set", reset, true);
    assert(!takeCommand(command));
    sendSetting("reset_usage_group1_pulses", reset.c_str());
    sendSetting("reset_usage_group1_pulses", reset.c_str());
    assert(takeCommand(command) && command.kind == Command::Kind::ResetGroupCounter && command.index == 1 &&
           command.value == unsigned(usage::Group::Pulses));
    assert(!takeCommand(command));
    sendSetting("name_left_single", "");
    assert(takeCommand(command) && command.kind == Command::Kind::DoseName && command.text.front() == '\0');
    sendSetting("secondary_scale", "");
    if constexpr (groupCount == 2)
        assert(takeCommand(command) && command.kind == Command::Kind::AssignScale && command.index == 1 && command.value == 0);
    else
        assert(!takeCommand(command));
    sendSetting("timed_right_double", "27435");
    assert(takeCommand(command) && command.kind == Command::Kind::TimedDose && command.index == 3 && command.value == 27435);
    sendSetting("cleaning_cycles", "255");
    assert(takeCommand(command) && command.kind == Command::Kind::Cleaning && command.index == 2 && command.value == 255);
    for (int i = 0; i < 4; ++i)
        sendSetting("cleaning_cycles", "9");
    sendSetting("cleaning_cycles", "10");
    assert(pending.size() == 4);
    setCommandAccess(CommandAccess::Operation);
    setCommandAccess(CommandAccess::Free);
    assert(!takeCommand(command) && pending.empty());
    sendSetting("scale_mode", "Volumetric");
    sendSetting("cleaning_cycles", "7");
    setCommandAccess(CommandAccess::Operation);
    for (int i = 0; i < 8; ++i)
        sendSetting("cleaning_cycles", "6");
    assert(!takeCommand(command));
    sendSetting("scale_mode", "Volumetric");
    setCommandAccess(CommandAccess::Free);
    assert(!takeCommand(command));

    // The MQTT task resumes an interrupted enqueue after STOP.
    beforeSend = [] { setCommandAccess(CommandAccess::Operation); setCommandAccess(CommandAccess::Free); };
    sendSetting("cleaning_cycles", "7");
    beforeSend = nullptr;
    assert(!takeCommand(command));

    sendSetting("scale_mode", "Volumetric");
    setCommandAccess(CommandAccess::Programming);
    sendSetting("cleaning_cycles", "8");
    assert(!takeCommand(command));
    sendSetting("cancel_arm", "PRESS");
    assert(takeCommand(command) && command.kind == Command::Kind::CancelArm);
    sendSetting("scale_mode", "Volumetric");
    sendSetting("clear_diagnostics", "PRESS");
    setCommandAccess(CommandAccess::Free);
    assert(!takeCommand(command));
    sendSetting("reset_usage", "PRESS"); // The old un-ticketed payload is no longer a command.
    assert(!takeCommand(command));
    sendSetting("scale_mode", "Volumetric");
    assert(!takeCommand(command));
    setCommandAccess(CommandAccess::WeightSession);
    sendSetting("cancel_arm", "PRESS");
    assert(takeCommand(command) && command.kind == Command::Kind::CancelArm);
    setCommandAccess(CommandAccess::Free);
}

void testBleSettings()
{
    using Result = CommandResult;
    auto &setting = *service.characteristics[0];
    auto &config = *service.characteristics[1];
    NimBLEConnInfo connection(1);
    auto status = [&](uint8_t id, Result result) {
        assert((setting.read(connection) == std::vector<uint8_t>{1, id, uint8_t(result), 3}));
    };
    auto write = [&](std::initializer_list<uint8_t> bytes) {
        setting.write(connection, bytes.begin(), bytes.size());
    };
    const auto before = writes;
    network::processSettings(false);
    connection.encrypted = false;
    assert(setting.read(connection).empty() && config.read(connection).empty());
    assert(service.characteristics[2]->read(connection).empty());
    write({1, 70, 0x80, 0});
    network::processSettings(false);
    assert(writes == before);
    connection.encrypted = true;
    const std::vector<uint8_t> expected{1, 3, 0x5b, 7, 'f', 'i', 'r', 's', 't', 0, 'o', 'l', 'd', 0, 'u', 0};
    assert(config.read(connection) == expected);

    write({1});
    status(0, Result::Invalid);
    write({1, 71, 0, 0});
    status(0, Result::Invalid); // A partial transfer does not replace the last reply.
    network::disconnected();
    write({1, 71, 0x81, 0});
    status(71, Result::Invalid);
    write({1, 72, 0x80, 2});
    network::processSettings(false);
    status(72, Result::Invalid);
    write({1, 73, 0x80, 0});
    write({1, 74, 0x80, 0});
    status(74, Result::Busy);
    const auto accesses = storageAccesses;
    network::processSettings(true);
    assert(storageAccesses == accesses);
    status(73, Result::Busy);
    write({1, 75, 0x80, 0});
    failWrite = true;
    network::processSettings(false);
    failWrite = false;
    status(75, Result::StorageError);
    assert(writes == before);
    assert(config.read(connection) == expected);
}

void testSettingsReplacement(network::Settings &settings)
{
    assert(WiFi.ssid == "first" && broker.host == "old");
    testBleSettings();
    testCommandBurst();
    testReconfiguration();
    settings = saved;
    // A second save supersedes the first after dequeue but before client startup.
    failRead = true;
    submit(false, false, 0);
    assert(writes == 2 && !saved.wifiPassword[0] && !saved.password[0]);
    failRead = false;
}
}

void xQueueOverwrite(QueueHandle_t queue, const network::Settings *settings)
{
    assert(*queue == sizeof(saved));
    saved = *settings;
    ++applied;
}

uint8_t linkStatus()
{
    auto &setting = *service.characteristics.front();
    NimBLEConnInfo connection(1);
    return setting.read(connection).at(3);
}

std::vector<uint8_t> configReadback()
{
    NimBLEConnInfo connection(1);
    return service.characteristics[1]->read(connection);
}

uint8_t tlsIssueReadback()
{
    NimBLEConnInfo connection(1);
    const auto status = service.characteristics[2]->read(connection);
    assert(status.size() == 1);
    return status.front();
}

void publishJournal(uint32_t events)
{
    homeAssistant::Details details{};
    details.diagnostics.size = events;
    network::publishDetails(details);
}

// Each queue wait gives the test control between iterations of the real FreeRTOS task.
bool xQueueReceive(QueueHandle_t queue, network::Settings *settings, TickType_t wait)
{
    assert(*queue == sizeof(saved));
    static int step = -1;
    static unsigned plainClients = 0;
    static unsigned configsBefore = 0;
    network::Command command;
    if (checkRunning)
    {
        assert(wait == 100 && WiFi.isConnected() && broker.host.empty()); // Wi-Fi first, the broker after the check.
        checkRunning = false;
        return false;
    }
    if (updateInstalling)
    {
        assert(wait == 1000 && saved.tls && !broker.tlsClients && tlsLog.empty()); // No second TLS connection.
        updateInstalling = false;
        return false;
    }
    switch (step++)
    {
    case -1:
        return false; // No configuration received yet.
    case 0:
        assert(!skippedCheck); // The initial read is pending, not confirmed disabled.
        assert(wait == 250 && !WiFi.isConnected());
        *settings = saved;
        return true;
    case 1:
        assert((testSntpCalls == std::vector<std::string>{"poll", "0:pool.ntp.org", "1:time.google.com", "2:null", "init"}));
        testSntpCalls.clear();
        testSettingsReplacement(*settings);
        return true;
    case 2:
        assert((testSntpCalls == std::vector<std::string>{"stop", "poll", "0:pool.ntp.org", "1:time.google.com", "2:null", "init"}));
        assert(broker.host == "old" && linkStatus() == 1); // A superseded connection is never reported online.
        sendSetting("cleaning_cycles", "9");
        assert(!network::takeCommand(command));
        *settings = saved;
        return true;
    case 3:
        assert(broker.host == "ha");
        testCommandBurst();
        sendSetting("cleaning_cycles", "7");
        network::pause(true);
        assert(!network::takeCommand(command));
        sendSetting("cleaning_cycles", "8");
        assert(pending.empty());
        break;
    case 4:
    case 5:
        // A timeout must not fall through to the 30 s Wi-Fi retry during a long OTA.
        assert(wait > 0 && wait <= 1000 && WiFi.ssid.empty() && broker.host.empty());
        fake::now += 31000;
        break;
    case 6:
        assert(WiFi.starts == 3 && WiFi.ssid.empty() && broker.host.empty());
        *settings = {1883, "second", "", "new"};
        return true;
    case 7:
        assert(wait > 0 && wait <= 1000 && WiFi.starts == 3 && broker.host.empty());
        network::pause(false);
        break;
    case 8:
        assert(WiFi.starts == 4 && WiFi.ssid == "second" && broker.host == "new");
        network::pause(true);
        *settings = {};
        return true;
    case 9:
        // Re-enable the link and work through Wi-Fi, broker and discovery failures in order.
        assert(wait == 250 && WiFi.ssid.empty() && broker.host.empty());
        network::pause(false);
        WiFi.available = false;
        *settings = saved;
        return true;
    case 10:
        assert(wait == 1000 && WiFi.starts == 5 && broker.host.empty());
        fake::now += 29999;
        break;
    case 11:
        assert(wait == 1000 && WiFi.starts == 5);
        ++fake::now;
        break;
    case 12:
        assert(wait == 1000 && WiFi.starts == 6);
        broker.destroys = 0;
        broker.subscriptions = 0;
        WiFi.available = true;
        broker.failure = FakeBroker::Failure::Init;
        testSntpCalls.clear();
        checkRunning = true;
        break;
    case 13:
        assert((testSntpCalls == std::vector<std::string>{"stop", "poll", "0:pool.ntp.org", "1:time.google.com", "2:null", "init"}));
        testSntpCalls.clear();
        assert(wait == 1000 && broker.host.empty() && !broker.destroys);
        WiFi.event(ARDUINO_EVENT_WIFI_STA_DISCONNECTED); // The station has recovered before the next poll.
        assert(WiFi.isConnected());
        broker.failure = FakeBroker::Failure::Register;
        break;
    case 14:
        assert(testSntpCalls.empty()); // A recovered disconnect between polls does not reconfigure SNTP.
        assert(wait == 1000 && broker.host.empty() && !broker.event && broker.destroys == 1);
        broker.failure = FakeBroker::Failure::Start;
        break;
    case 15:
        assert(wait == 1000 && broker.host.empty() && !broker.event && broker.destroys == 2);
        broker.failure = FakeBroker::Failure::Subscribe;
        break;
    case 16:
        assert(wait == 1000 && broker.host == "ha" && broker.availability == "offline");
        broker.failure = FakeBroker::Failure::None;
        broker.failedTopic = "homeassistant/binary_sensor/test/filling/config";
        break;
    case 17:
        assert(wait == 1000 && broker.availability == "offline");
        broker.failedTopic.clear();
        broker.reconnectAfterTopic = "homeassistant/select/test/scale_mode/config";
        break;
    case 18:
        assert(wait == 1000 && broker.availability == "offline");
        broker.failedTopic = "brewpilot/test/availability";
        break;
    case 19:
        assert(wait == 1000 && broker.availability == "offline" && !broker.states);
        broker.failedTopic.clear();
        break;
    case 20:
        assert(wait == 100 && broker.availability == "online" && broker.subscriptions == 5 && !broker.states);
        assert(broker.discovery.at("homeassistant/text/test/machine_name/config").find("Saved Café") != std::string::npos);
        assert(broker.discovery.at("homeassistant/update/test/firmware/config").find("Saved Café") != std::string::npos);
        sendCommandTopic("brewpilot/test/firmware_install/set", "ticket", true);
        sendCommandTopic("brewpilot/test/firmware_install/set", "ticket", false, true);
        sendCommandTopic("brewpilot/other/firmware_install/set", "ticket");
        assert(!releaseCommands);
        sendSetting("firmware_install", "ticket");
        assert(releaseCommands == 1);
        sendSetting("machine_name", "New Café");
        assert(network::takeCommand(command) && command.kind == network::Command::Kind::MachineName);
        checkRenaming(command.text.data());
        snapshot.doseFreshness = 1234;
        assert(network::detailsRequested() && !network::detailsRequested());
        {
            homeAssistant::Details details{};
            details.usage.machine[size_t(usage::Machine::PumpMs)] = 9876543210;
            network::publishDetails(details);
        }
        snapshotReady = true;
        break;
    case 21:
        assert(wait == 100 && broker.states == 1 && broker.lastState.find(R"("pump":"OFF")") != std::string::npos);
        assert(broker.lastState.find(R"("shots":0,"last_shot_group":null)") != std::string::npos);
        assert(broker.lastState.find("backflush_cycles") == std::string::npos);
        assert(broker.lastState.find(R"("scale_mode":"Volumetric")") != std::string::npos);
        assert(broker.lastDetails.find(R"("usage_pump_ms":9876543210)") != std::string::npos);
        assert(broker.lastDetails.find(R"("machine_name":"New Café")") != std::string::npos);
        assert(broker.details == 1 && broker.diagnostics == 1);
        assert(broker.discovery.at("homeassistant/text/test/machine_name/config").find(R"("unique_id":"test_machine_name")") != std::string::npos);
        configsBefore = broker.configs;
        {
            homeAssistant::Details repeated{};
            repeated.usage.machine[size_t(usage::Machine::PumpMs)] = 9876543210;
            network::publishDetails(repeated);
        }
        {
            const auto payload = actionPayload("confirm_mode_timed");
            sendSetting("confirm_mode_timed", payload.c_str());
            assert(network::takeCommand(command) && command.kind == network::Command::Kind::ConfirmMode &&
                   command.index == uint8_t(DoseMode::Timed) && command.value == 1234);
            sendSetting("confirm_mode_timed", payload.c_str());
            assert(!network::takeCommand(command));
        }
        sendSetting("scale_mode", "Brew by weight");
        assert(!network::takeCommand(command));
        fake::now += 999;
        break;
    case 22:
    {
        assert(wait == 100 && broker.states == 1);
        assert(broker.configs - configsBefore == 14 + 12 * groupCount);
        assert(broker.details == 1 && broker.diagnostics == 1);
        const auto clear = actionPayload("clear_diagnostics");
        network::setCommandAccess(CommandAccess::Programming);
        sendSetting("clear_diagnostics", clear.c_str());
        network::setCommandAccess(CommandAccess::Free);
        sendSetting("clear_diagnostics", clear.c_str());
        assert(!network::takeCommand(command));
        homeAssistant::Details changed{};
        changed.usage.machine[size_t(usage::Machine::PumpMs)] = 43;
        changed.diagnostics.size = 1;
        network::publishDetails(changed);
        fake::heapExhausted = true; // The changed journal is due, but there is no memory to send it.
        broker.failedTopic = "brewpilot/test/maintenance";
        snapshot.shot = {.seq = 260, .group = 1, .pulses = 731}; // A new shot publishes before the 1 Hz refresh.
        break;
    }
    case 23:
    {
        assert(wait == 100 && broker.states == 2 && broker.lastState.find(R"("scale_mode":"Volumetric")") != std::string::npos);
        assert(broker.lastState.find(R"("shots":260,"last_shot_group":1)") != std::string::npos);
        assert(broker.lastState.find(R"("last_shot_pulses":731)") != std::string::npos);
        assert(broker.details == 1 && broker.diagnostics == 1);
        fake::heapExhausted = false;
        broker.failedTopic.clear();
        configsBefore = broker.configs;
        snapshot.doseFreshness = 4321;
        homeAssistant::Details changed{};
        changed.usage.machine[size_t(usage::Machine::PumpMs)] = 43;
        changed.diagnostics.size = 1;
        network::publishDetails(changed);
        snapshot.machine.flags = 2;
        break;
    }
    case 24:
        assert(wait == 100 && broker.states == 3 && broker.lastState.find(R"("pump":"ON")") != std::string::npos);
        assert(broker.configs - configsBefore == 7);
        assert(broker.details == 2 && broker.diagnostics == 2); // The skipped journal follows with the next sample.
        assert(broker.lastDiagnostics.find(R"({"diagnostic_events":1,"diagnostic_history":{"events":[{)") == 0);
        assert(broker.lastDetails.find(R"("usage_pump_ms":43)") != std::string::npos);
        {
            const auto clear = actionPayload("clear_target_left_single");
            sendCommandTopic("brewpilot/test/clear_target_left_single/set", clear, true);
            assert(!network::takeCommand(command));
            sendSetting("clear_target_left_single", clear.c_str());
            assert(network::takeCommand(command) && command.kind == network::Command::Kind::ClearTarget && command.value == 4321);
        }
        WiFi.available = false;
        break;
    case 25:
    {
        assert(wait == 1000 && broker.states == 3);
        testSntpCalls.clear();
        WiFi.available = true;
        const auto oldUnusedReset = actionPayload("reset_usage");
        sendSetting("cleaning_cycles", "9");
        assert(pending.size() == 1);
        broker.event(nullptr, nullptr, MQTT_EVENT_DISCONNECTED, nullptr);
        sendSetting("cleaning_cycles", "9");
        assert(pending.size() == 1);
        broker.connect();
        assert(!network::takeCommand(command));
        sendSetting("reset_usage", oldUnusedReset.c_str());
        assert(!network::takeCommand(command));
        broker.event(nullptr, nullptr, MQTT_EVENT_DISCONNECTED, nullptr);
        break;
    }
    case 26:
        assert((testSntpCalls == std::vector<std::string>{"stop", "poll", "0:pool.ntp.org", "1:time.google.com", "2:null", "init"}));
        assert(testClockSync == clockSyncCallback);
        assert(wait == 1000 && broker.states == 3);
        sendSetting("firmware_install", "ticket");
        assert(releaseCommands == 1);
        network::pause(true);
        break;
    case 27:
    {
        assert(wait == 250 && broker.host.empty() && WiFi.ssid.empty() && broker.states == 3);
        plainClients = broker.plainClients;
        network::pause(false);
        uint8_t wifiOnly[]{1, 0, 0, 'C', 'a', 'f', 'e', 0, 'w', 'i', 'f', 'i', 'p', 'a', 's', 's', 0, 0, 0, 0};
        const auto priorWrites = writes;
        submitPacket(wifiOnly, sizeof(wifiOnly), 3);
        assert(writes == priorWrites);
        wifiOnly[0] = network::plainPacket;
        submitPacket(wifiOnly, sizeof(wifiOnly), 0);
        *settings = saved;
        return true;
    }
    case 28:
        assert(wait == 1000 && WiFi.isConnected() && WiFi.ssid == "Cafe" && linkStatus() == 3);
        assert(broker.host.empty() && broker.plainClients == plainClients && !broker.tlsClients);
        assert((configReadback() == std::vector<uint8_t>{1, 1, 0, 0, 'C', 'a', 'f', 'e', 0, 0, 0}));
        WiFi.available = false;
        break;
    case 29:
        assert(wait == 1000 && linkStatus() == 1 && !network::takeCommand(command));
        WiFi.available = true;
        break;
    case 30:
    {
        assert(wait == 1000 && WiFi.isConnected() && linkStatus() == 3 && broker.host.empty());
        bundleAvailable = false;
        auto keepFromWifiOnly = network::encode({8883, "Cafe", "\xff", "broker.net", "u", "\xff", 0, true});
        submitPacket(keepFromWifiOnly.bytes, keepFromWifiOnly.length, 3);
        const uint8_t tls[]{0x82, 0xb3, 0x22, 'C', 'a', 'f', 'e', 0, 0xff, 0,
                            'b', 'r', 'o', 'k', 'e', 'r', '.', 'n', 'e', 't', 0, 'u', 0, 's', 0};
        submitPacket(tls, sizeof(tls), 0);
        assert(saved.tls && saved.port == 8883 && !strcmp(saved.wifiPassword, "wifipass"));
        assert((configReadback() == std::vector<uint8_t>{0x82, 3, 0xb3, 0x22, 'C', 'a', 'f', 'e', 0,
                                                        'b', 'r', 'o', 'k', 'e', 'r', '.', 'n', 'e', 't', 0, 'u', 0}));
        const auto before = writes;
        submit(true, true, 3); // An explicit plain write still cannot retain TLS credentials.
        assert(writes == before && saved.tls);
        updateInstalling = true;
        *settings = saved;
        return true;
    }
    case 31:
        assert(tlsLog == "TLS trust bundle unavailable");
        assert(tlsIssueReadback() == 4);
        [[fallthrough]];
    case 32:
    case 33:
    case 34:
    case 35:
    case 36:
    case 37:
        // The broker client's own retries stay on TLS, with no subscription or telemetry until verified.
        assert(wait == 1000 && WiFi.isConnected() && linkStatus() == 2 && broker.states == 3);
        assert(broker.tlsClients == 1 && broker.plainClients == plainClients && broker.subscriptions == 5);
        assert(!network::takeCommand(command));
        bundleAvailable = true;
        issuerTrusted = step != 32;
        broker.hostnameMatches = step != 33;
        broker.certificate.valid_to.year = step == 34 ? 2001 : 2099;
        broker.certificate.valid_from.year = step == 35 ? 2098 : 2000;
        wallClock = step == 36 ? std::numeric_limits<std::time_t>::max() : step == 37 ? 0 : syncedTime;
        tlsLog = {};
        broker.connect();
        if (step == 32 || step == 33)
            assert(tlsLog == "TLS certificate verification failed" && tlsIssueReadback() == 3);
        else if (step == 34 || step == 35)
            assert(tlsLog == "TLS certificate outside its validity dates" && tlsIssueReadback() == 2);
        else if (step == 36 || step == 37)
            assert(tlsLog == "TLS needs a synchronized clock" && tlsIssueReadback() == 1);
        break;
    case 38:
    {
        assert(wait == 100 && linkStatus() == 3 && broker.states == 4 && broker.subscriptions == 6);
        assert(broker.plainClients == plainClients && broker.availability == "online" && tlsIssueReadback() == 0);
        const auto reset = actionPayload("reset_usage");
        sendCommandTopic("brewpilot/test/reset_usage/set", reset, true);
        assert(!network::takeCommand(command));
        sendSetting("reset_usage", reset.c_str());
        sendSetting("reset_usage", reset.c_str());
        assert(pending.size() == 1);
        broker.hostnameMatches = false;
        broker.connect();
        assert(tlsIssueReadback() == 3);
        auto keepOnDowngrade = network::encode({8883, "Cafe", "\xff", "broker.net", "u", "\xff"});
        keepOnDowngrade.bytes[0] = 2;
        submitPacket(keepOnDowngrade.bytes, keepOnDowngrade.length, 3);
        auto plain = stored;
        plain.bytes[0] = 2;
        submitPacket(plain.bytes, plain.length, 0);
        assert(tlsIssueReadback() == 0); // The old client's failure no longer describes the saved endpoint.
        assert(!network::takeCommand(command)); // Discard destructive commands from the retired connection.
        *settings = saved;
        return true;
    }
    case 39:
    case 40:
    case 41:
        assert(wait == 100 && linkStatus() == 3 && broker.states >= 5 && broker.subscriptions == 7);
        assert(broker.plainClients == plainClients + 1 && broker.host == "broker.net" && broker.availability == "online");
        assert(!saved.tls && configReadback().front() == 1);
        if (step <= 41)
        {
            homeAssistant::Details unchanged{};
            network::publishDetails(unchanged);
            if (step == 41)
                fake::now += 60000;
            break;
        }
        assert(broker.details == 4 && broker.diagnostics == 3); // The unchanged journal is retained, not repeated.
        sendSetting("firmware_install", "");
        assert(releaseCommands == 2);
        broker.connect();
        broker.failedTopic = "homeassistant/update/test/firmware/config";
        break;
    case 42:
        assert(wait == 1000);
        broker.failedTopic.clear();
        broker.firmwareState.clear();
        broker.reconnectAfterTopic = "homeassistant/update/test/firmware/config";
        break;
    case 43:
        assert(wait == 1000 && broker.firmwareState.empty());
        break;
    case 44:
        assert(wait == 100 && broker.firmwareState == "{}");
        firmware = {R"({"update_percentage":10})", R"({"ready":false})", "next"};
        broker.failedTopic = "homeassistant/update/test/firmware/config";
        break;
    case 45:
        assert(broker.firmwareState == "{}" && broker.firmwareStatus == "{}");
        broker.failedTopic = "brewpilot/test/firmware/state";
        break;
    case 46:
        assert(broker.firmwareState == "{}" && broker.firmwareStatus == "{}");
        broker.failedTopic = "brewpilot/test/firmware/status";
        break;
    case 47:
        assert(broker.firmwareState == firmware.state && broker.firmwareStatus == "{}");
        broker.failedTopic.clear();
        fake::heapExhausted = true;
        publishJournal(2);
        break;
    case 48:
        assert(broker.diagnostics == 3);
        publishJournal(2); // Still no memory.
        break;
    case 49:
        assert(broker.diagnostics == 3);
        fake::heapExhausted = false;
        broker.failedTopic = "brewpilot/test/diagnostics";
        publishJournal(2);
        break;
    case 50:
        assert(broker.diagnostics == 3);
        broker.failedTopic.clear();
        publishJournal(2); // A failed send is not remembered as sent.
        break;
    default:
        assert(broker.diagnostics == 4);
        assert(broker.firmwareState == firmware.state && broker.firmwareStatus == firmware.attributes);
        throw Finished{};
    }
    return false;
}

// Bluetooth and Home Assistant share these two functions. Ends with the given name set.
static void checkRenaming(const char *name)
{
    using network::displayedName;
    using network::setDisplayName;
    assert(displayedName() == "Saved Café");
    failNameWrite = true;
    assert(setDisplayName("Not saved", false) == CommandResult::StorageError);
    assert(savedName == "Saved Café" && displayedName() == "Saved Café");
    failNameWrite = false;
    assert(setDisplayName(name, true) == CommandResult::Busy);
    assert(setDisplayName("two\nlines", false) == CommandResult::Invalid);
    assert(setDisplayName(std::string(33, 'a'), false) == CommandResult::Invalid);
    assert(setDisplayName("Caf\xc3", false) == CommandResult::Invalid); // Cut within a character.
    assert(setDisplayName("Saved Café", false) == CommandResult::Ok && !nameWrites);

    loseNameWriteAck = true; // Saved, but not confirmed: the readback decides.
    assert(setDisplayName(std::string(32, 'a'), false) == CommandResult::Ok && displayedName() == std::string(32, 'a'));
    nameRead = PreferenceHelper::Read::Unavailable;
    assert(setDisplayName("Unknown", false) == CommandResult::StorageError && displayedName().empty() && nameFault);
    loseNameWriteAck = false;
    assert(setDisplayName("Too early", false) == CommandResult::StorageError && savedName == "Unknown");
    fake::now += 5000;
    network::processSettings(true);
    network::processSettings(false); // Still unreadable, so the next retry waits again.
    nameRead = PreferenceHelper::Read::Loaded;
    network::processSettings(false);
    assert(displayedName().empty() && nameFault);
    fake::now += 5000;
    network::processSettings(false);
    assert(displayedName() == "Unknown" && !nameFault);

    nameWrites = 0;
    assert(setDisplayName("   ", false) == CommandResult::Ok && savedName.empty() && displayedName() == "test");
    assert(setDisplayName("", false) == CommandResult::Ok && nameWrites == 1);
    assert(setDisplayName(name, false) == CommandResult::Ok && savedName == "New Café" && displayedName() == name);
}

int main()
{
    network::Command command;
    network::processSettings(false);
    assert(!network::takeCommand(command));
    const auto start = [](NimBLEService &service) {
        network::start("test");
        for (auto *endpoint : network::characteristics())
            if (endpoint)
                service.addCharacteristic(endpoint);
    };
    const auto assertUnavailableNetwork = [&] {
        NimBLEService failed;
        start(failed);
        assert(!networkTask && allocatedQueues.empty());
        network::Command pending;
        assert(!network::takeCommand(pending) && !network::detailsRequested());
        network::processSettings(false);
        network::publishDetails({});
        assert(!detailsSample);
        assert(failed.characteristics.empty());
    };
    for (auto allocation : {QueueAllocation::Transfer, QueueAllocation::Settings, QueueAllocation::Commands, QueueAllocation::Details})
    {
        failQueue = allocation;
        nameRead = PreferenceHelper::Read::Unavailable; // Also from the very first start.
        assertUnavailableNetwork();
        assert(network::displayedName().empty() && nameFault);
    }
    failQueue = QueueAllocation::None;
    nameRead = PreferenceHelper::Read::Loaded;
    failNetworkTask = true;
    savedName.clear();
    assertUnavailableNetwork();
    savedName = "Saved Café";
    failNetworkTask = false;

    NimBLEService inactive;
    unavailableRead = true;
    nameRead = PreferenceHelper::Read::Unavailable;
    start(inactive);
    assert(networkTask && inactive.characteristics.size() == 3 && !saved.port && network::settingsUnreadable());
    nameRead = PreferenceHelper::Read::Loaded;
    const auto enabled = stored;
    fake::now += 5000;
    network::processSettings(false); // Still unavailable, so the next retry waits again.
    unavailableRead = false;
    fake::now += 4999;
    network::processSettings(false);
    ++fake::now;
    network::processSettings(true);
    assert(network::settingsUnreadable() && !applied);
    network::processSettings(false);
    assert(!network::settingsUnreadable() && applied == 1 && !strcmp(saved.ssid, "first"));

    // An edit can be the first successful read. Only a saved one replaces the recovered settings.
    NimBLEConnInfo peer(1);
    for (const uint8_t type : {2, 0})
    {
        saved = {};
        unavailableRead = true;
        start(inactive);
        unavailableRead = false;
        const uint8_t edit[]{1, 60, 0x80, type};
        inactive.characteristics[0]->write(peer, edit, sizeof(edit));
        network::processSettings(false);
        assert(!network::settingsUnreadable() && saved.port == (type ? 1883 : 0));
    }
    assert(applied == 3 && writes == 1 && saved.generation == 1);
    // A forget can reach flash even when its acknowledgement is lost during startup recovery.
    stored = enabled;
    unavailableRead = true;
    start(inactive);
    unavailableRead = false;
    const uint8_t forget[]{1, 61, 0x80, 0};
    inactive.characteristics[0]->write(peer, forget, sizeof(forget));
    loseWriteAck = true;
    network::processSettings(false);
    loseWriteAck = false;
    assert(inactive.characteristics[0]->read(peer).at(2) == uint8_t(CommandResult::StorageError));
    assert(applied == 3 && network::settingsUnreadable());
    fake::now += 5000;
    network::processSettings(false);
    assert(applied == 4 && !saved.ssid[0] && !network::settingsUnreadable());
    writes = 0;
    stored = {};
    NimBLEService unconfigured;
    start(unconfigured);
    assert(!network::settingsUnreadable() && !saved.port);
    assert((unconfigured.characteristics[1]->read(peer) == std::vector<uint8_t>{1, 0, 0, 0, 0, 0, 0}));
    stored = {{99}, 1};
    NimBLEService corrupt;
    failDrop = true;
    start(corrupt);
    assert(network::settingsUnreadable() && !saved.port && stored.bytes[0] == 99);
    failDrop = false;
    NimBLEService dropped;
    start(dropped);
    assert(!network::settingsUnreadable() && !saved.port && !stored.length);
    assert((dropped.characteristics[1]->read(peer) == std::vector<uint8_t>{1, 0, 0, 0, 0, 0, 0}));
    stored = network::encode({});
    NimBLEService disabled;
    start(disabled);
    assert(networkTask && disabled.characteristics.size() == 3 && !saved.port && !network::settingsUnreadable());
    stored = network::encode({0, "wifi-only", "password"});
    NimBLEService wifiOnly;
    start(wifiOnly);
    assert(networkTask && !saved.port && !strcmp(saved.ssid, "wifi-only") && !network::settingsUnreadable());
    stored = enabled;
    start(service);
    assert(networkTask && service.characteristics.size() == 3 && saved.port == 1883);
    esp_sntp_set_time_sync_notification_cb(clockSyncCallback);
    try { networkTask(nullptr); }
    catch (const Finished &)
    {
        return 0;
    }
    return 1;
}
