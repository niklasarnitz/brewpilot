#include <Arduino.h>
#if defined(ARDUINO_ARCH_ESP32)
#include <driver/gpio.h>
#include <esp_intr_alloc.h>
#include <esp_task_wdt.h>
#include <nvs_flash.h>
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
#include "network/HomeAssistantMachine.h"
#include "network/Network.h"
#include "network/ReleaseService.h"
#include "config/BoardPins.h"
#include "config/BuildIdentity.h"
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

#if defined(ARDUINO_ARCH_ESP32) && !defined(BREWPILOT_FIRMWARE_VERSION)
#include <BrewPilotFirmwareVersion.h>
const char build::version[] = BREWPILOT_FIRMWARE_VERSION;
#endif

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

#if defined(ARDUINO_ARCH_ESP32)
extern "C" esp_err_t __real_nvs_flash_init();
extern "C" esp_err_t __wrap_nvs_flash_init()
{
    // Both pinned startup libraries erase the default partition on these two errors.
    // Leave it intact and report init failure so callers don't use unavailable storage.
    const auto error = __real_nvs_flash_init();
    return error == ESP_ERR_NVS_NO_FREE_PAGES || error == ESP_ERR_NVS_NEW_VERSION_FOUND ? ESP_FAIL : error;
}
#endif

diagnostics::Health diagnostics::health()
{
    wifi_ap_record_t accessPoint{};
    const int16_t rssi = esp_wifi_sta_get_ap_info(&accessPoint) == ESP_OK ? accessPoint.rssi : 0;
    static nvs_stats_t storage{};
    static bool statsAvailable = false;
    static uint32_t sampledAt = millis() - 60000;
    const auto now = millis();
    if (!state.settingsBlockedByOperation() && !state.programming.busy() && now - sampledAt >= 60000)
    {
        statsAvailable = nvs_get_stats(nullptr, &storage) == ESP_OK;
        sampledAt = now;
    }
    Health snapshot{build::version, BREWPILOT_PCB_REV, build::machine,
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
    journal.begin(preferenceHelper, resetReason, build::version);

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

static void processProtocolRequests(bool waterOperationBlocked, bool ownedAtStart)
{
    const auto machine = [&] {
        const bool programming = ownedAtStart || state.programming.busy();
        return protocol::Machine{volumetricsHelper, stateHandler, shotHistory, preferenceHelper,
                                 waterOperationBlocked || programming,
                                 waterOperationBlocked || (programming && !volumetricsHelper.scale.reservesProgramming())};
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
    const bool blockedBeforeDecision = state.settingsBlockedByOperation();
    const bool wasProgramming = state.programming.busy();
    auto &control = volumetricsHelper.scale;
    auto &dose = volumetricsHelper.dose;
    const auto armedGroup = [](const ScaleControl &scale) {
        return scale.calibrationState() == doses::Calibration::Armed ? scale.calibrationTarget() : 0;
    };
    const int beforePoll = armedGroup(control);
    // The radio belongs to the firmware update while one runs.
    if (state.updatingFirmware)
        control.endSearch();
    control.poll(volumetricsHelper.scaleEnabled() && !state.updatingFirmware);
    inputHandler.readInputs(state, {beforePoll, armedGroup(control)}, volumetricsHelper.dose.intent());
    stateHandler.handleState();
    stateHandler.applyOutputs(stateActor);
    if (stateHandler.persist(preferenceHelper, firmwareUpdate::canWriteNewShotSlots()))
        publishHistory(shotHistory.entries());
    // Preserve the stop pass, and re-check reservations after each independent queue.
    const bool operationBlocksEdits = blockedBeforeDecision || state.settingsBlockedByOperation();
    const auto programming = [&] { return wasProgramming || state.programming.busy(); };
    const auto externalEditAllowed = [&] { return !operationBlocksEdits && !programming(); };
    network::pause(firmwareUpdate::needsBleRadio());
    network::processSettings(!externalEditAllowed());
    network::setCommandBusy(operationBlocksEdits, programming());
    homeAssistant::processCommand(volumetricsHelper, stateHandler, preferenceHelper,
                                  operationBlocksEdits, externalEditAllowed());
    processProtocolRequests(operationBlocksEdits, wasProgramming);
    network::setCommandBusy(state.settingsBlockedByOperation(), state.programming.busy());
    const bool idle = externalEditAllowed();
    releaseService::setMachineReady(idle && stateHandler.readyForFirmwareUpdate(false), firmwareUpdate::bootConfirmed(),
                                    !stateHandler.readyForFirmwareUpdate());
    const auto snapshot = stateHandler.snapshot();
    journal.condition(Code::SettingsUnreadable, uint8_t(diagnostics::Setting::Network), network::settingsUnreadable());
    journal.condition(Code::SettingsUnreadable, uint8_t(diagnostics::Setting::LanIdentity), lan::identityCorrupt());
    journal.condition(Code::BoilerFill, 0, snapshot.boilerFillWarning, stateHandler.probe().raw);
    if constexpr (FLOWMETERS_ACTIVE && GROUP_ONE_ACTIVE)
        journal.condition(Code::NoFlow, 1, snapshot.one.noFlow, snapshot.one.current);
    if constexpr (FLOWMETERS_ACTIVE && GROUP_TWO_ACTIVE)
        journal.condition(Code::NoFlow, 2, snapshot.two.noFlow, snapshot.two.current);
    const auto cleaningStorage = volumetricsHelper.cleaningStorage();
    const auto activity = volumetricsHelper.activity(state.updatingFirmware);
    publishSnapshot({snapshot, dose.settings().names,
                     dose.editRevision(),
                     uint8_t(cleaningStorage == cleaning::Storage::Ready ? volumetricsHelper.cleaning().cycles : 0),
                     activity, dose.settings().mode, dose.settings().targets});
    homeAssistant::publishMaintenance(volumetricsHelper, stateHandler, activity);
    journal.persist(preferenceHelper, idle);
    if (idle)
        lan::persistIdentity();
    const auto outputs = state.outputs();
    releaseService::persist(idle, !outputs.pump() && !outputs.tea);
    loopWorkUs = uint32_t(esp_timer_get_time() - startedAt);
    maxLoopWorkUs = std::max(maxLoopWorkUs, loopWorkUs);

    delay(10);
}
