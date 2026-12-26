#include <Arduino.h>
#include <esp_timer.h>

#include "Health.h"
#include "Log.h"
#include "Radios.h"
#include "input/FlowMeterPins.h"
#include "input/InputHandler.h"
#include "ota/FirmwareUpdate.h"
#include "ota/ReleaseService.h"
#include "output/StateActor.h"
#include "state/StateHandler.h"
#include "storage/Diagnostics.h"
#include "storage/ShotHistory.h"

PreferenceHelper preferenceHelper;
MachineSettings machineSettings(preferenceHelper);
ShotHistory shotHistory;
ButtonEvent buttonEvent{};
State state{machineSettings.programming};
StateHandler stateHandler(state, buttonEvent, machineSettings, shotHistory);
StateActor stateActor;
InputHandler inputHandler(buttonEvent);
static Radios radios{machineSettings, stateHandler, shotHistory, preferenceHelper};
static bool machineReady = false;

using diagnostics::journal;

void setup()
{
    // Constructors touch no hardware. Drive every relay inactive first.
    stateActor.setup();
    stateHandler.setup();
    inputHandler.setup();

    Serial.begin(115200);
    if (!diagnostics::begin(preferenceHelper))
        return;
    if (!startFlowMeters(stateHandler))
    {
        journal.record(diagnostics::Code::FlowSetup);
        appLog("BOOT", "Flow interrupts unavailable; machine disabled");
        return;
    }

    machineSettings.setup();
    shotHistory.load(preferenceHelper);
    stateHandler.usageCounters().load(preferenceHelper);
    startSerialLog();
    releaseService::begin();
    radios.start();
    machineReady = true;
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

    auto &scale = machineSettings.scale;
    if (state.updatingFirmware)
        scale.endSearch(); // The radio belongs to the update.
    scale.poll(stateHandler.scaleWanted());
    inputHandler.readInputs(state, machineSettings.dose.intent());
    stateHandler.handleState();
    stateHandler.applyOutputs(stateActor);
    stateHandler.persist(preferenceHelper, firmwareUpdate::canWriteNewShotSlots());

    // Operations ending in this pass still block edits until the next one.
    const bool blocked = wasBlocked || state.settingsBlockedByOperation();
    radios.processCommands(state, blocked, wasProgramming);
    const bool idle = !blocked && !wasProgramming && !state.programming.busy();
    releaseService::setMachineReady(idle && stateHandler.readyForFirmwareUpdate(false), firmwareUpdate::bootConfirmed(),
                                    !stateHandler.readyForFirmwareUpdate());

    const auto snapshot = stateHandler.snapshot();
    diagnostics::journalConditions(snapshot, stateHandler.probe().raw);
    radios.publish(snapshot);
    if (const auto failure = releaseService::takeInstallFailure())
    {
        journal.record(diagnostics::Code::FirmwareInstall, 0, *failure);
        journal.writeSoon(); // A restart may follow.
    }
    journal.persist(preferenceHelper, idle);
    const auto outputs = state.outputs();
    releaseService::persist(idle, !outputs.pump() && !outputs.tea);
    diagnostics::recordLoopWork(uint32_t(esp_timer_get_time() - startedAt));
    delay(10);
}
