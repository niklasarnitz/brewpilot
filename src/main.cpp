#include <Arduino.h>
#if defined(ARDUINO_ARCH_ESP32)
#include <driver/gpio.h>
#include <esp_intr_alloc.h>
#include <esp_task_wdt.h>
#endif

#include "Log.h"
#include "ble/Ble.h"
#include "network/Network.h"
#include "config/BoardPins.h"
#include "config/SelectedMachine.h"
#include "input/ButtonEvents.h"
#include "input/InputHandler.h"
#include "output/StateActor.h"
#include "state/State.h"
#include "state/StateHandler.h"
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

void scale::invalidateScale()
{
    stateActor.scaleLost();
}

void IRAM_ATTR groupOneFlowMeterHandler(void *)
{
    stateHandler.groupOneFlowMeterPulseInterrupt();
}

void IRAM_ATTR groupTwoFlowMeterHandler(void *)
{
    stateHandler.groupTwoFlowMeterPulseInterrupt();
}

static bool setupFlowMeters()
{
    // Arduino's GPIO dispatcher lives in flash on this SDK. Use the IDF IRAM service
    // directly so bonding or another flash operation cannot mask flow pulses.
    if (gpio_install_isr_service(ESP_INTR_FLAG_IRAM) != ESP_OK)
        return false;
    const auto attach = [](uint8_t pin, gpio_isr_t handler) {
        pinMode(pin, INPUT); // R9 / R8 provide external 10k pull-ups.
        return gpio_set_intr_type(gpio_num_t(pin), GPIO_INTR_NEGEDGE) == ESP_OK &&
               gpio_isr_handler_add(gpio_num_t(pin), handler, nullptr) == ESP_OK;
    };
    if constexpr (GROUP_ONE_ACTIVE)
        if (!attach(pins::GROUP_ONE_FLOW_METER, groupOneFlowMeterHandler))
            return false;
    if constexpr (GROUP_TWO_ACTIVE)
        return attach(pins::GROUP_TWO_FLOW_METER, groupTwoFlowMeterHandler);
    else
        return true;
}

void setup()
{
    // Constructors of the globals above touch no hardware. Outputs come first so every relay is driven
    // inactive before anything else runs.
    stateActor.setup();
    stateHandler.setup();
    inputHandler.setup();

    Serial.begin(115200);

    // Arduino's void helper can silently leave loopTask unsubscribed. Verify the
    // current task before starting interrupts, BLE or any machine operation.
    enableLoopWDT();
    const auto status = esp_task_wdt_status(nullptr);
    if (status != ESP_OK)
    {
        appLog("BOOT", "Loop watchdog unavailable (%d); machine disabled", status);
        return;
    }

    if constexpr (FLOWMETERS_ACTIVE)
    {
        if (!setupFlowMeters())
        {
            appLog("BOOT", "Flow interrupts unavailable; machine disabled");
            return;
        }
    }

    // Load Volumetric Settings
    volumetricsHelper.setup();
    shotHistory.load(preferenceHelper);
    backflushMailbox.publish({1, 0, volumetricsHelper.backflushCycles(), backflush::Result::Saved});
    startSerialLog();
    startBle();
    publishHistory(shotHistory.entries());
    machineReady = true;
}

void loop()
{
    if (!machineReady)
    {
        delay(1000);
        return;
    }
    state.updatingFirmware = firmwareUpdate::loop(stateHandler.readyForFirmwareUpdate(), state.outputs().fill);
    const bool wasBusy = state.backflushSettingBusy();
    const bool wasProgramming = state.programming.busy();
    auto &control = volumetricsHelper.scale;
    const auto armedGroup = [&] {
        return control.calibrationState() == doses::Calibration::Armed ? control.calibrationTarget() : 0;
    };
    const int beforePoll = armedGroup();
    // The radio belongs to the firmware update while one runs.
    control.update(scale::pollClient(control.enabled() && !state.updatingFirmware, control.tareRequest()));
    inputHandler.readInputs(state, {beforePoll, armedGroup()}, control.doseIntent());
    stateHandler.handleState();
    stateHandler.applyOutputs(stateActor);
    // Apply stops before writing learned settings or finished shots to flash, and write nothing while a group
    // valve is open: a flash write can stall the loop and delay valve closure.
    const bool mayWrite = !state.groupValveOpen();
    if (mayWrite)
        stateHandler.saveLearnedSettings();
    if (control.settled() && shotHistory.commit(control.lastShotWeight()))
        publishHistory(shotHistory.entries());
    if (mayWrite)
        shotHistory.save(preferenceHelper);
    const bool busy = wasBusy || state.backflushSettingBusy();
    network::pause(state.updatingFirmware);
    network::processSettings(busy);
    // Protect the stop pass and re-evaluate ownership between independent request queues.
    const auto programming = [&] { return wasProgramming || state.programming.busy(); };
    network::setCommandBusy(busy, programming());
    network::Command command;
    if (network::takeCommand(command))
    {
        using Kind = network::Command::Kind;
        // The network task queues only valid settings, never Kind::None.
        if (command.kind == Kind::Cycles)
        {
            if (volumetricsHelper.saveBackflushCycles(uint8_t(command.value), busy) == backflush::Result::Saved)
            {
                auto reply = backflushMailbox.read();
                reply.count = uint8_t(command.value);
                backflushMailbox.publish(reply);
            }
        }
        else if (command.kind == Kind::Mode)
            control.setMode(scale::Mode(command.value), busy || programming(), preferenceHelper);
        else if (command.kind == Kind::Target)
            control.setTarget(command.index, command.value, busy || programming(), preferenceHelper);
        else
            volumetricsHelper.setDose(command.index, command.value, busy || programming());
    }
    volumetricsHelper.processBackflushSetting(backflushMailbox, busy);
    scale::Request request;
    if (takeScaleRequest(request))
        control.configure(request, busy || programming(), preferenceHelper,
                          state.updatingFirmware || (programming() && !control.reservesProgramming()));
    doses::Request doseRequest;
    if (takeDoseRequest(doseRequest))
        volumetricsHelper.configureDoses(doseRequest, busy || programming());
    network::setCommandBusy(state.backflushSettingBusy(), state.programming.busy());
    publishSnapshot({stateHandler.snapshot(), control.status(), volumetricsHelper.doseStatus()});

    delay(10);
}
