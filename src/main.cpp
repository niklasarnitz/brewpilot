#include <Arduino.h>
#if defined(ARDUINO_ARCH_ESP32)
#include <driver/gpio.h>
#include <esp_intr_alloc.h>
#include <esp_task_wdt.h>
#endif
#include <algorithm>
#include <esp_system.h>
#include <esp_timer.h>
#include <esp_wifi.h>
#include <nvs.h>

#include "Health.h"
#include "Log.h"
#include "ble/Ble.h"
#include "network/Lan.h"
#include "network/LanCommands.h"
#include "network/Maintenance.h"
#include "network/Network.h"
#include "network/ReleaseService.h"
#include "config/BoardPins.h"
#include "config/SelectedMachine.h"
#include "input/ButtonEvents.h"
#include "input/InputHandler.h"
#include "output/StateActor.h"
#include "state/State.h"
#include "state/StateHandler.h"
#include "storage/Diagnostics.h"
#include "storage/PreferenceHelper.h"
#include "storage/ShotHistory.h"
#include "storage/VolumetricsHelper.h"

PreferenceHelper preferenceHelper;
VolumetricsHelper volumetricsHelper(preferenceHelper);
ShotHistory shotHistory;
ButtonEvent buttonEvent{};
State state{volumetricsHelper.programming};
StateHandler stateHandler(state, buttonEvent, volumetricsHelper, shotHistory);
StateActor stateActor;
InputHandler inputHandler(buttonEvent);
static bool machineReady = false;
static int resetReason;
static uint32_t loopWorkUs;
static uint32_t maxLoopWorkUs;

using diagnostics::Code;
using diagnostics::journal;

diagnostics::Health diagnostics::health()
{
    wifi_ap_record_t accessPoint{};
    const int16_t rssi = esp_wifi_sta_get_ap_info(&accessPoint) == ESP_OK ? accessPoint.rssi : 0;
    static nvs_stats_t storage{};
    static bool statsAvailable = false;
    static uint32_t sampledAt = millis() - 60000;
    const auto now = millis();
    if (!state.backflushSettingBusy() && !state.programming.busy() && now - sampledAt >= 60000)
    {
        statsAvailable = nvs_get_stats(nullptr, &storage) == ESP_OK;
        sampledAt = now;
    }
    Health snapshot{BREWPILOT_FIRMWARE_VERSION, BREWPILOT_PCB_REV, telemetry::machine,
                    uint32_t(esp_timer_get_time() / 1000000), journal.entries().boot,
                    esp_get_free_heap_size(), esp_get_minimum_free_heap_size(), resetReason,
                    loopWorkUs, maxLoopWorkUs, rssi, statsAvailable, storage.used_entries,
                    storage.free_entries, storage.total_entries, stateHandler.probe(), {}};
    if constexpr (FLOWMETERS_ACTIVE && GROUP_ONE_ACTIVE)
        snapshot.flow[0] = stateHandler.flowMeter(1).sample();
    if constexpr (FLOWMETERS_ACTIVE && GROUP_TWO_ACTIVE)
        snapshot.flow[1] = stateHandler.flowMeter(2).sample();
    return snapshot;
}

void scale::invalidateScale(ClientSlot slot)
{
    stateActor.scaleLost(slot);
}

static void IRAM_ATTR flowMeterHandler(void *context)
{
    static_cast<FlowMeter *>(context)->pulse();
}

static bool setupFlowMeters()
{
    // Arduino's GPIO dispatcher lives in flash on this SDK. Use the IDF IRAM service
    // directly so bonding or another flash operation cannot mask flow pulses.
    if (gpio_install_isr_service(ESP_INTR_FLAG_IRAM) != ESP_OK)
        return false;
    const auto attach = [](uint8_t pin, FlowMeter &meter) {
        pinMode(pin, INPUT); // R9 / R8 provide external 10k pull-ups.
        return gpio_set_intr_type(gpio_num_t(pin), GPIO_INTR_NEGEDGE) == ESP_OK &&
               gpio_isr_handler_add(gpio_num_t(pin), flowMeterHandler, &meter) == ESP_OK;
    };
    if constexpr (GROUP_ONE_ACTIVE)
        if (!attach(pins::GROUP_ONE_FLOW_METER, stateHandler.flowMeter(1)))
            return false;
    if constexpr (GROUP_TWO_ACTIVE)
        return attach(pins::GROUP_TWO_FLOW_METER, stateHandler.flowMeter(2));
    else
        return true;
}

void setup()
{
    // Constructors of the globals above touch no hardware. Outputs come first so every installed relay is driven
    // inactive before anything else runs.
    stateActor.setup();
    stateHandler.setup();
    inputHandler.setup();

    Serial.begin(115200);
    resetReason = esp_reset_reason();
    diagnostics::watchClock();
    journal.begin(preferenceHelper, resetReason, BREWPILOT_FIRMWARE_VERSION);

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

    if constexpr (FLOWMETERS_ACTIVE)
    {
        if (!setupFlowMeters())
        {
            journal.record(Code::FlowSetup);
            appLog("BOOT", "Flow interrupts unavailable; machine disabled");
            return;
        }
    }

    // Load Volumetric Settings
    volumetricsHelper.setup();
    shotHistory.load(preferenceHelper);
    stateHandler.usageCounters().load(preferenceHelper);
    startSerialLog();
    startBle();
    publishHistory(shotHistory.entries());
    machineReady = true;
}

static void processProtocolRequests(bool busy)
{
    const protocol::Machine machine{volumetricsHelper, stateHandler, shotHistory, preferenceHelper, busy};
    static protocol::Session bleSession;
    protocol::Request request;
    if (const auto token = takeProtocolRequest(request))
    {
        if (bleSession.token != token)
            bleSession = {token, 0};
        publishProtocolReply(protocol::execute(machine, bleSession, request));
    }
    lan::processCommands(machine);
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
    state.updatingFirmware = firmwareUpdate::loop(stateHandler.readyForFirmwareUpdate(), state.outputs().fill);
    const bool wasBusy = state.backflushSettingBusy();
    const bool wasProgramming = state.programming.busy();
    auto &control = volumetricsHelper.scale;
    auto &dose = volumetricsHelper.dose;
    const auto armedGroup = [&] {
        return control.calibrationState() == doses::Calibration::Armed ? control.calibrationTarget() : 0;
    };
    const int beforePoll = armedGroup();
    // The radio belongs to the firmware update while one runs.
    control.poll(volumetricsHelper.scaleEnabled() && !state.updatingFirmware);
    inputHandler.readInputs(state, {beforePoll, armedGroup()}, volumetricsHelper.dose.intent());
    stateHandler.handleState();
    stateHandler.applyOutputs(stateActor);
    if (stateHandler.persist(preferenceHelper, firmwareUpdate::canWriteNewShotSlots()))
        publishHistory(shotHistory.entries());
    const bool busy = wasBusy || state.backflushSettingBusy();
    network::pause(firmwareUpdate::needsBleRadio());
    network::processSettings(busy);
    // Protect the stop pass and re-evaluate ownership between independent request queues.
    const auto programming = [&] { return wasProgramming || state.programming.busy(); };
    network::setCommandBusy(busy, programming());
    network::Command command;
    if (network::takeCommand(command))
    {
        using Kind = network::Command::Kind;
        switch (command.kind)
        {
        case Kind::Target:
            volumetricsHelper.dose.setWeightTarget(command.index, command.value, busy || programming());
            break;
        // The setting epoch blocks maintenance while busy and on the pass that closes the outputs.
        case Kind::Cleaning:
        {
            cleaning::Settings values;
            values.*cleaning::fields[command.index] = command.value;
            volumetricsHelper.editCleaning(1u << command.index, values, busy || programming());
        }
            break;
        case Kind::ResetAll:
            stateHandler.usageCounters().resetAll();
            break;
        case Kind::ResetGroup:
            stateHandler.usageCounters().resetGroup(command.index);
            break;
        case Kind::ResetGroupCounter:
            stateHandler.usageCounters().reset(command.index, usage::Group(command.value));
            break;
        case Kind::ResetMachineCounter:
            stateHandler.usageCounters().reset(usage::Machine(command.index));
            break;
        case Kind::ResetCleaning:
            stateHandler.usageCounters().resetCleaning(command.index);
            break;
        case Kind::ClearDiagnostics:
            journal.clear();
            break;
        case Kind::DoseName:
        case Kind::MachineName:
        {
            const auto end = std::find(command.text.begin(), command.text.end(), '\0');
            const std::string_view name(command.text.data(), size_t(end - command.text.begin()));
            if (command.kind == Kind::MachineName)
                network::setDisplayName(name);
            else
                dose.setName(command.index, name, false);
        }
            break;
        case Kind::ConfirmMode:
            protocol::setMode({volumetricsHelper, stateHandler, shotHistory, preferenceHelper, false},
                              command.index, command.value);
            break;
        case Kind::TeaTime:
            volumetricsHelper.writeTeaWaterSetting(command.value);
            break;
        case Kind::ClearTarget:
            if (command.value == protocol::doseRevision(dose))
            {
                auto targets = dose.settings().targets;
                targets[command.index] = 0;
                dose.setTargets(dose.settings().mode, targets);
            }
            break;
        case Kind::CancelArm:
            if (control.calibrationState() == doses::Calibration::Armed)
                control.calibrate(0, control.calibrationTarget());
            else
            {
                const auto program = control.reading(true).program;
                if (program == scale::Program::Open || program == scale::Program::Armed)
                    control.program(scale::Program::Idle, 0);
            }
            break;
        case Kind::TimedDose:
        {
            auto targets = dose.settings().targets;
            targets[command.index] = command.value;
            dose.setTargets(DoseMode::Timed, targets);
        }
            break;
        case Kind::ProgramWeight:
            if (dose.ready() && dose.settings().mode != DoseMode::BrewByWeight &&
                control.program(scale::Program::Open, 0) == 0)
                control.program(scale::Program::Armed, command.value);
            break;
        case Kind::Calibrate:
            control.calibrate(1, command.index);
            break;
        case Kind::AssignScale:
        {
            scale::Identity primary{{}, uint8_t(command.text[6]), scale::Driver(command.text[7])};
            std::copy_n(command.text.begin(), primary.address.size(), primary.address.begin());
            auto secondary = control.secondaryIdentity();
            if constexpr (groupCount == 2)
            {
                if (command.index == 1)
                {
                    secondary = command.value ? std::optional(primary) : std::nullopt;
                    // The shared setter rejects an empty primary before touching either assignment.
                    primary = control.scaleIdentity().value_or(scale::Identity{});
                }
            }
            control.setScaleAssignments(primary, secondary, false, preferenceHelper);
            break;
        }
        default: // The network task queues only valid settings, never Kind::None.
            volumetricsHelper.setDose(command.index, command.value, busy || programming());
            break;
        }
    }
    scale::Request request;
    if (takeScaleRequest(request))
        volumetricsHelper.configureScale(request, busy || programming(),
                                         state.updatingFirmware || (programming() && !control.reservesProgramming()));
    doses::Request doseRequest;
    if (takeDoseRequest(doseRequest))
        volumetricsHelper.configureDoses(doseRequest, busy || programming());
    processProtocolRequests(busy || programming());
    network::setCommandBusy(state.backflushSettingBusy(), state.programming.busy());
    releaseService::setMachineReady(!busy && !programming() && stateHandler.readyForFirmwareUpdate(),
                                    firmwareUpdate::bootConfirmed());
    const auto snapshot = stateHandler.snapshot();
    journal.condition(Code::SettingsUnreadable, uint8_t(diagnostics::Setting::Network), network::settingsUnreadable());
    journal.condition(Code::SettingsUnreadable, uint8_t(diagnostics::Setting::LanIdentity), lan::identityCorrupt());
    journal.condition(Code::BoilerFill, 0, snapshot.boilerFillWarning, stateHandler.probe().raw);
    if constexpr (FLOWMETERS_ACTIVE && GROUP_ONE_ACTIVE)
        journal.condition(Code::NoFlow, 1, snapshot.one.noFlow, snapshot.one.current);
    if constexpr (FLOWMETERS_ACTIVE && GROUP_TWO_ACTIVE)
        journal.condition(Code::NoFlow, 2, snapshot.two.noFlow, snapshot.two.current);
    const auto scaleStatus = volumetricsHelper.scaleStatus();
    const auto cleaningStorage = volumetricsHelper.cleaningStorage();
    publishSnapshot({snapshot, scaleStatus, volumetricsHelper.doseStatus(), dose.settings().names,
                     protocol::doseRevision(dose),
                     uint8_t(cleaningStorage == cleaning::Storage::Ready ? volumetricsHelper.cleaning().cycles : 0)});
    if (network::maintenanceRequested())
    {
        static homeAssistant::Maintenance maintenance;
        maintenance.settings = volumetricsHelper.cleaning();
        maintenance.cleaningStorage = cleaningStorage;
        maintenance.cleaning = stateHandler.cleaningStatus();
        maintenance.usage = stateHandler.usageCounters().values();
        maintenance.health = diagnostics::health();
        maintenance.diagnostics = journal.entries();
        maintenance.doses = dose.settings();
        maintenance.scale = control.scaleIdentity();
        maintenance.program = scale::Program(scaleStatus[5]);
        maintenance.calibration = control.calibrationState();
        maintenance.teaMs = volumetricsHelper.getTeaWaterSetting();
        maintenance.secondaryScale = control.secondaryIdentity();
        maintenance.calibrationGroup = uint8_t(control.calibrationTarget());
        for (int group = firstGroup; group < int(firstGroup + groupCount); ++group)
        {
            const auto reading = control.reading(volumetricsHelper.scaleEnabled() && !state.updatingFirmware, group);
            maintenance.groupScales[group - 1] = {reading.link, control.forGroup(group).liveWeight(millis())};
        }
        network::publishMaintenance(maintenance);
    }
    journal.persist(preferenceHelper, !busy && !programming());
    loopWorkUs = uint32_t(esp_timer_get_time() - startedAt);
    maxLoopWorkUs = std::max(maxLoopWorkUs, loopWorkUs);

    delay(10);
}
