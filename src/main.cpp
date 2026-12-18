#include <Arduino.h>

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
State state{};
StateHandler stateHandler(state, buttonEvent, volumetricsHelper, shotHistory);
StateActor stateActor(state);
InputHandler inputHandler(buttonEvent);

void IRAM_ATTR groupOneFlowMeterHandler()
{
    stateHandler.groupOneFlowMeterPulseInterrupt();
}

void IRAM_ATTR groupTwoFlowMeterHandler()
{
    stateHandler.groupTwoFlowMeterPulseInterrupt();
}

void setup()
{
    // Constructors of the globals above touch no hardware. Outputs come first so every relay is driven
    // inactive before anything else runs.
    stateActor.setup();
    stateHandler.setup();
    inputHandler.setup();

    Serial.begin(115200);

    // R9 / R8 provide external 10k pull-ups for the flow meters.
    if constexpr (GROUP_ONE_ACTIVE)
    {
        pinMode(pins::GROUP_ONE_FLOW_METER, INPUT);
        if constexpr (FLOWMETERS_ACTIVE)
            attachInterrupt(digitalPinToInterrupt(pins::GROUP_ONE_FLOW_METER), groupOneFlowMeterHandler, FALLING);
    }
    if constexpr (GROUP_TWO_ACTIVE)
    {
        pinMode(pins::GROUP_TWO_FLOW_METER, INPUT);
        if constexpr (FLOWMETERS_ACTIVE)
            attachInterrupt(digitalPinToInterrupt(pins::GROUP_TWO_FLOW_METER), groupTwoFlowMeterHandler, FALLING);
    }

    // Load Volumetric Settings
    volumetricsHelper.setup();
    shotHistory.load(preferenceHelper);
    backflushMailbox.publish({1, 0, volumetricsHelper.backflushCycles(), backflush::Result::Saved});
    startBle();
    publishHistory(shotHistory.entries());

    // Reboot, and with it switch all outputs off, if loop() ever hangs.
    enableLoopWDT();
}

void loop()
{
    state.updatingFirmware = firmwareUpdate::loop(stateHandler.readyForFirmwareUpdate(), state.isFillingBoiler);
    const bool wasBusy = state.backflushSettingBusy();
    const bool wasProgramming = state.programmingTarget != ProgrammingTarget::NONE;
    auto &control = volumetricsHelper.scale;
    // The radio belongs to the firmware update while one runs.
    control.update(scale::pollClient(control.enabled() && !state.updatingFirmware, control.tareRequest()));
    inputHandler.readInputs(state);
    stateHandler.handleState();
    stateHandler.abortUnsafeDose();
    stateActor.loop();
    // Apply stops before writing learned settings or finished shots to flash, and write nothing while a group
    // valve is open: a flash write can stall the loop and masks the flow-meter interrupts until it completes.
    const bool mayWrite = !state.groupValveOpen();
    if (mayWrite)
        volumetricsHelper.saveLearnedSettings();
    if (control.settled() && shotHistory.commit(control.lastShotWeight()))
        publishHistory(shotHistory.entries());
    if (mayWrite)
        shotHistory.save(preferenceHelper);
    const bool busy = wasBusy || state.backflushSettingBusy();
    network::pause(state.updatingFirmware);
    network::processSettings(busy);
    const bool programming = wasProgramming || state.programmingTarget != ProgrammingTarget::NONE;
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
            control.setMode(scale::Mode(command.value), busy || programming, preferenceHelper);
        else if (command.kind == Kind::Target)
            control.setTarget(command.index, command.value, busy || programming, preferenceHelper);
        else
            volumetricsHelper.setDose(command.index, command.value, busy || programming);
    }
    volumetricsHelper.processBackflushSetting(backflushMailbox, busy);
    scale::Request request;
    if (takeScaleRequest(request))
        control.configure(request, busy || programming, preferenceHelper);
    doses::Request doseRequest;
    if (takeDoseRequest(doseRequest))
        volumetricsHelper.configureDoses(doseRequest, busy || programming);
    publishSnapshot({stateHandler.snapshot(), control.status(), volumetricsHelper.doseStatus()});

    delay(10);
}
