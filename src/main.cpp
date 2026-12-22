#include <Arduino.h>
#include <esp_mac.h>
#include <esp_system.h>
#if defined(ARDUINO_ARCH_ESP32)
#include <esp_task_wdt.h>
#endif
#include <esp_timer.h>

#include "Health.h"
#include "Log.h"
#include "ble/Ble.h"
#include "config/SelectedMachine.h"
#include "input/ButtonEvents.h"
#include "input/FlowMeterPins.h"
#include "input/InputHandler.h"
#include "network/HomeAssistantMachine.h"
#include "network/Lan.h"
#include "network/LanCommands.h"
#include "network/Network.h"
#include "ota/ReleaseService.h"
#include "output/StateActor.h"
#include "protocol/Published.h"
#include "state/State.h"
#include "state/StateHandler.h"
#include "storage/Diagnostics.h"
#include "storage/MachineSettings.h"
#include "storage/PreferenceHelper.h"
#include "storage/ShotHistory.h"

#if defined(ARDUINO_ARCH_ESP32) && !defined(BREWPILOT_FIRMWARE_VERSION)
#include <BrewPilotFirmwareVersion.h>
const char build::version[] = BREWPILOT_FIRMWARE_VERSION;
#endif

PreferenceHelper preferenceHelper;
MachineSettings machineSettings(preferenceHelper);
ShotHistory shotHistory;
ButtonEvent buttonEvent{};
State state{machineSettings.programming};
StateHandler stateHandler(state, buttonEvent, machineSettings, shotHistory);
StateActor stateActor;
InputHandler inputHandler(buttonEvent);
static bool machineReady = false;

using diagnostics::Code;
using diagnostics::journal;

// The radios may fail; the keypad works without them.
static void startRadios()
{
    uint8_t mac[6];
    if (esp_efuse_mac_get_default(mac) != ESP_OK)
    {
        appLog("BLE", "Factory MAC unavailable; continuing with USB only");
        return;
    }
    network::start(telemetry::deviceName(mac).data(), telemetry::factoryId(mac).data());
    startBle(mac);
}

void setup()
{
    // Constructors of the globals above touch no hardware. Outputs come first so every installed relay is driven
    // inactive before anything else runs.
    stateActor.setup();
    stateHandler.setup();
    inputHandler.setup();

    Serial.begin(115200);
    diagnostics::watchClock();
    journal.begin(preferenceHelper, esp_reset_reason(), build::version);

    // Arduino's void helper can silently leave loopTask unsubscribed. Verify the
    // current task before starting interrupts, BLE or any machine operation.
    enableLoopWDT();
    const auto status = esp_task_wdt_status(nullptr);
    if (status != ESP_OK)
    {
        journal.record(Code::WatchdogUnavailable, 0, status);
        appLog("BOOT", "Loop watchdog unavailable (%d); machine disabled", status);
        return;
    }

    if (!startFlowMeters(stateHandler))
    {
        journal.record(Code::FlowSetup);
        appLog("BOOT", "Flow interrupts unavailable; machine disabled");
        return;
    }

    machineSettings.setup();
    shotHistory.load(preferenceHelper);
    stateHandler.usageCounters().load(preferenceHelper);
    startSerialLog();
    startRadios();
    machineReady = true;
}

static void processProtocolRequests(bool waterOperationBlocked, bool ownedAtStart)
{
    const auto machine = [&] {
        const bool programming = ownedAtStart || state.programming.busy();
        return protocol::Machine{machineSettings, stateHandler, shotHistory, preferenceHelper,
                                 waterOperationBlocked || programming,
                                 waterOperationBlocked || (programming && !machineSettings.scale.reservesProgramming())};
    };
    static protocol::Session bleSession;
    protocol::Request request;
    if (const auto token = takeProtocolRequest(request))
    {
        if (bleSession.token != token)
            bleSession = {token, 0};
        publishProtocolReply(protocol::execute(machine(), bleSession, request));
    }
    lan::processCommands(machine());
}

// Reads the scale and keypad, decides, switches the outputs and saves finished work.
static void runMachine()
{
    auto &control = machineSettings.scale;
    const auto armedGroup = [&] {
        return control.calibrationState() == doses::Calibration::Armed ? control.calibrationTarget() : 0;
    };
    const int beforePoll = armedGroup();
    // The radio belongs to the firmware update while one runs.
    control.poll(machineSettings.scaleEnabled() && !state.updatingFirmware);
    inputHandler.readInputs(state, {beforePoll, armedGroup()}, machineSettings.dose.intent());
    stateHandler.handleState();
    stateHandler.applyOutputs(stateActor);
    stateHandler.persist(preferenceHelper, firmwareUpdate::canWriteNewShotSlots());
}

// Applies queued edits from the network, Home Assistant and the app. Each queue may claim the programming
// reservation, so the next one checks it again.
static void processCommands(bool waterOperationBlocked, bool wasProgramming)
{
    const auto programming = [&] { return wasProgramming || state.programming.busy(); };
    network::pause(firmwareUpdate::needsBleRadio());
    network::processSettings(waterOperationBlocked || programming());
    network::setCommandBusy(waterOperationBlocked, programming());
    homeAssistant::processCommand(machineSettings, stateHandler, preferenceHelper,
                                  waterOperationBlocked, !waterOperationBlocked && !programming());
    processProtocolRequests(waterOperationBlocked, wasProgramming);
    network::setCommandBusy(state.settingsBlockedByOperation(), state.programming.busy());
}

static void journalConditions(const telemetry::Snapshot &snapshot)
{
    journal.condition(Code::SettingsUnreadable, uint8_t(diagnostics::Setting::Network), network::settingsUnreadable());
    journal.condition(Code::SettingsUnreadable, uint8_t(diagnostics::Setting::LanIdentity), lan::identityCorrupt());
    journal.condition(Code::BoilerFill, 0, snapshot.boilerFillWarning, stateHandler.probe().raw);
    if constexpr (FLOWMETERS_ACTIVE)
        journal.condition(Code::NoFlow, 1, snapshot.one.noFlow, snapshot.one.current);
    if constexpr (FLOWMETERS_ACTIVE && GROUP_TWO_ACTIVE)
        journal.condition(Code::NoFlow, 2, snapshot.two.noFlow, snapshot.two.current);
}

static void publish(const telemetry::Snapshot &snapshot)
{
    const auto &dose = machineSettings.dose;
    const auto &doses = dose.settings();
    const auto activity = machineSettings.scale.activity(machineSettings.scaleEnabled() && !state.updatingFirmware);
    const auto &log = shotHistory.entries();
    publishSnapshot({snapshot, doses.names, dose.editRevision(), activity, doses.mode, doses.targets,
                     log.records[shots::newest(log) % shots::capacity]});
    homeAssistant::publishMaintenance(machineSettings, stateHandler, activity);
}

void loop()
{
    if (!machineReady)
    {
        journal.persist(preferenceHelper, true); // Setup left the outputs off.
        delay(1000);
        return;
    }
    const auto startedAt = esp_timer_get_time();
    const bool settled = stateHandler.readyForFirmwareUpdate();
    state.updatingFirmware = firmwareUpdate::loop(settled, state.outputs().fill,
                                                  !settled && stateHandler.readyForFirmwareUpdate(false),
                                                  releaseService::directRestartAllowed());
    const bool wasBlocked = state.settingsBlockedByOperation();
    const bool wasProgramming = state.programming.busy();
    runMachine();
    // An operation or programming session that ended in this pass still blocks edits until the next one.
    const bool waterOperationBlocked = wasBlocked || state.settingsBlockedByOperation();
    processCommands(waterOperationBlocked, wasProgramming);
    const bool idle = !waterOperationBlocked && !wasProgramming && !state.programming.busy();
    releaseService::setMachineReady(idle && stateHandler.readyForFirmwareUpdate(false), firmwareUpdate::bootConfirmed(),
                                    !stateHandler.readyForFirmwareUpdate());

    const auto snapshot = stateHandler.snapshot();
    journalConditions(snapshot);
    publish(snapshot);

    journal.persist(preferenceHelper, idle);
    if (idle)
        lan::persistIdentity();
    const auto outputs = state.outputs();
    releaseService::persist(idle, !outputs.pump() && !outputs.tea);
    diagnostics::recordLoopWork(uint32_t(esp_timer_get_time() - startedAt));

    delay(10);
}
