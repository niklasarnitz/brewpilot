#include "Scenarios.h"
#include "StateMachineFixture.h"
#include <iterator>
#include <string_view>
#include <unity.h>

void bleTelemetry()
{
    const uint8_t mac[]{0, 1, 0xab, 0xcd, 0xef, 0x23};
    const std::string name = telemetry::deviceName(mac).data();
    require(name == (machineConfig.groupTwoActive ? "BrewPilot-M29-0001ABCDEF23" : "BrewPilot-S27-0001ABCDEF23"),
            "advertised name must preserve factory MAC order and leading zeros");
    const std::string info = telemetry::info(mac).data();
    require(info == (machineConfig.groupTwoActive
                         ? R"({"protocol":4,"machine":"la-cimbali-m29-select","pcb":"9.8","firmware":"v7.6.5-test","id":"0001ABCDEF23"})"
                         : R"({"protocol":4,"machine":"rancilio-s27","pcb":"9.8","firmware":"v7.6.5-test","id":"0001ABCDEF23"})"),
            "info exposes the factory ID and network modes without changing the model and update fields");

    using Frame = std::array<uint8_t, 20>;
    const scale::Activity activity{scale::Program::Armed, 1, 2, {0x1234, 0x5678},
        {{{scale::Link::Ready, scale::Phase::Running, -258}, {scale::Link::Off, scale::Phase::Idle, INT32_MIN}}}};
    require(telemetry::encodeActivity(activity) == Frame{1, 2, 1, 2, 0x34, 0x12, 0x78, 0x56,
                uint8_t(scale::Link::Ready), 2, 0xfe, 0xfe, 0xff, 0xff, 0, 0, 0, 0, 0, 0x80},
            "scale activity preserves signed weights, calibration words and the absent-weight sentinel");

    StateMachineFixture machine;
    auto frame = [&] { return telemetry::encode(machine.handler.snapshot(), 0x12345678); };
    machine.volumes.dose.setTarget(Preset(Event::LEFT_SINGLE_ESPRESSO), DoseMode::Volumetric, 0x1234, false);
    machine.volumes.dose.setTarget(Preset(Event::RIGHT_DOUBLE_ESPRESSO), DoseMode::Volumetric, 70000, false);
    machine.pulses(1, 4);
    machine.tick(Event::LEFT_SINGLE_ESPRESSO, Event::RIGHT_DOUBLE_ESPRESSO);
    machine.pulses(1, 0x102);
    if constexpr (GROUP_TWO_ACTIVE)
        machine.pulses(2, 0x345);
    testProbe = 1001;
    machine.volumes.writeTeaWaterSetting(3000);
    machine.tick(Event::NONE, Event::NONE, true);
    const Frame expected = machineConfig.groupTwoActive
        ? Frame{2, 0xff, 0, 3, 0, 0, 0, 2, 2, 1, 0x34, 0x12, 0x45, 3, 255, 255, 0x78, 0x56, 0x34, 0x12}
        : Frame{2, 0xaf, 0, 7, 0, 0, 0, 1, 2, 1, 0x34, 0x12, 0, 0, 0, 0, 0x78, 0x56, 0x34, 0x12};
    require(frame() == expected, "full-cycle status frame layout changed");
    testProbe = 0;
    machine.tick(Event::CONTINUOUS, Event::CONTINUOUS, true);
    for (int sample = 0; sample < 2; ++sample) // Full reading, then end of overfill.
    {
        machine.tick(Event::NONE, Event::NONE, false, 2001);
        machine.tick();
    }
    require(frame()[2] == 7 && frame()[8] == 0 && frame()[10] == 0, "idle groups clear progress");
    machine.selectProgramming();
    machine.tick(Event::LEFT_SINGLE_ESPRESSO);
    machine.pulses(1, 65536);
    require(frame()[4] == 1 && frame()[8] == 255 && frame()[9] == 255 && frame()[10] == 0,
            "learning has no target and current pulses saturate");
    machine.tick(Event::CONTINUOUS);
    machine.tick(Event::AUTO_BACKFLUSH, Event::AUTO_BACKFLUSH);
    for (int cycle = 1; cycle <= 5; ++cycle)
    {
        require(frame()[2] == 6 && frame()[5] == cycle && (frame()[1] & 10) == 10,
                "backflush reports the extracting cycle");
        machine.tick(Event::NONE, Event::NONE, false, 10000);
        if (cycle < 5)
        {
            require(frame()[2] == 6 && frame()[5] == cycle && !(frame()[1] & 26) &&
                        frame()[6] == (machineConfig.groupTwoActive ? cycle : 0), "pause retains button and cycle only");
            machine.tick(Event::NONE, Event::NONE, false, 5000);
        }
    }
    require(frame()[2] == 7 && frame()[5] == 0, "backflush completion clears cycle");
}

void outputStateMatrix()
{
    for (unsigned mask = 0; mask < 16; ++mask)
    {
        StateMachineFixture machine;
        testProbe = mask & 1 ? 1001 : 0;
        machine.volumes.writeTeaWaterSetting(3000);
        machine.tick();
        machine.tick(mask & 2 ? Event::CONTINUOUS : Event::NONE, mask & 4 ? Event::CONTINUOUS : Event::NONE, mask & 8);
        machine.handler.applyOutputs(machine.actor);
        require(testPins[pins::RELAY_BOILER_FILL] == ((bool(mask & 1) != machineConfig.relayConfig.boilerFillInverted) ? HIGH : LOW),
                "boiler valve must follow only boiler fill state");
        require(testPins[pins::RELAY_GROUP_ONE] == ((bool(mask & 2) != machineConfig.relayConfig.groupOneInverted) ? HIGH : LOW),
                "group one valve must follow only group one state");
        // An absent group's valve stays closed whatever its state says.
        constexpr unsigned groupTwoMask = 4u * GROUP_TWO_ACTIVE;
        require(testPins[pins::RELAY_GROUP_TWO] ==
                    (bool(mask & groupTwoMask) != machineConfig.relayConfig.groupTwoInverted ? HIGH : LOW),
                "group two valve must follow only group two state");
        require(testPins[pins::RELAY_TEA] == ((bool(mask & 8) != machineConfig.relayConfig.teaInverted) ? HIGH : LOW),
                "tea valve must follow only tea state");
        // An absent group's state never runs the pump.
        const unsigned pumpMask = 1u | (machineConfig.groupOneActive ? 2u : 0u) | (machineConfig.groupTwoActive ? 4u : 0u);
        require(testPins[pins::RELAY_PUMP] == ((bool(mask & pumpMask) != machineConfig.relayConfig.pumpInverted) ? HIGH : LOW),
                "pump must serve either group or boiler, but not tea alone");
        machine.handler.applyOutputs(machine.actor); // Stable output must also remain correct without a transition.
        require(testPins[pins::RELAY_PUMP] == ((bool(mask & pumpMask) != machineConfig.relayConfig.pumpInverted) ? HIGH : LOW),
                "repeated actor loop must preserve pump command");
        machine.state.updatingFirmware = true;
        machine.handler.applyOutputs(machine.actor);
        const auto &relay = machineConfig.relayConfig;
        require(testPins[pins::RELAY_GROUP_ONE] == relay.groupOneInverted &&
                testPins[pins::RELAY_GROUP_TWO] == relay.groupTwoInverted && testPins[pins::RELAY_TEA] == relay.teaInverted &&
                testPins[pins::RELAY_PUMP] == (bool(mask & 1) != relay.pumpInverted),
                "OTA masks stale drink commands even before the next handler pass");
    }
}

void simultaneousProgrammingHasOneOwner()
{
    {
        StateMachineFixture competing;
        competing.tick(Event::CONTINUOUS, Event::CONTINUOUS);
        competing.tick(Event::CONTINUOUS_HELD, Event::CONTINUOUS_HELD);
        const auto owner = competing.state.programming.keypad();
        require((owner == ProgrammingTarget::GROUP_ONE && !competing.state.groupOne.open() && competing.state.groupTwo.open()) ||
                    (owner == ProgrammingTarget::GROUP_TWO && competing.state.groupOne.open() && !competing.state.groupTwo.open()),
                "simultaneous holds arm exactly one group while the other remains in normal Continuous");
        competing.tick(Event::CONTINUOUS, Event::CONTINUOUS);
        require(competing.state.programming.keypad() == ProgrammingTarget::NONE &&
                    !competing.state.groupOne.open() && !competing.state.groupTwo.open(),
                "both stops cancel the winner's selection and stop the non-owner normally");
    }
    StateMachineFixture machine;
    machine.volumes.dose.setTarget(Preset(Event::LEFT_SINGLE_ESPRESSO), DoseMode::Volumetric, 9, false);
    machine.volumes.dose.setTarget(Preset(Event::RIGHT_DOUBLE_ESPRESSO), DoseMode::Volumetric, 15, false);
    machine.volumes.writeTeaWaterSetting(3000);
    machine.selectProgramming();
    machine.tick(Event::LEFT_SINGLE_ESPRESSO, Event::RIGHT_DOUBLE_ESPRESSO, true);
    require(machine.state.programming.keypad() == ProgrammingTarget::GROUP_ONE,
            "simultaneous selection must have exactly one owner in handler order");
    machine.pulses(1, 11);
    machine.pulses(2, 15);
    machine.tick();
    require(machine.state.groupOne.open() && !machine.state.groupTwo.open(),
            "only the programming owner may bypass its normal dose");
    machine.tick(Event::CONTINUOUS, Event::NONE, false, 3000);
    require(machine.state.programming.keypad() == ProgrammingTarget::NONE && !machine.state.outputs().tea,
            "owner stop must leave programming and unrelated tea must keep its timer");
    require(pulseTarget(machine.volumes, Event::LEFT_SINGLE_ESPRESSO) == 11 &&
                pulseTarget(machine.volumes, Event::RIGHT_DOUBLE_ESPRESSO) == 15 &&
                machine.volumes.getTeaWaterSetting() == 3000,
            "simultaneous drinks must not overwrite each other's settings");

    StateMachineFixture pending;
    pending.volumes.dose.setTarget(Preset(Event::LEFT_SINGLE_ESPRESSO), DoseMode::Volumetric, 9, false);
    pending.selectProgramming();
    pending.tick(Event::LEFT_SINGLE_ESPRESSO, Event::CONTINUOUS);
    pending.pulses(1, 17);
    pending.tick(Event::CONTINUOUS);
    require(pending.state.programming.busy() && pending.state.programming.keypad() == ProgrammingTarget::NONE &&
                pending.state.groupTwo.open() && pulseTarget(pending.volumes, Event::LEFT_SINGLE_ESPRESSO) == 9,
            "group one's learned dose waits for group two's manual water before saving");
    const auto &counts = pending.handler.usageCounters().values().groups;
    const auto extractions = size_t(usage::Group::Extractions);
    pending.tick(Event::NONE, Event::CONTINUOUS_HELD, false, 2000);
    require(!pending.state.groupTwo.open() && !pending.state.programming.busy() && counts[1][extractions] == 1 &&
                pulseTarget(pending.volumes, Event::LEFT_SINGLE_ESPRESSO) == 17,
            "a failed programming claim stops and counts the manual pour, then allows the pending save");
    pending.selectProgramming(2);
    require(counts[1][extractions] == 1, "a successful programming entry excludes its flush from the beverage count");
}

void programmingIsGroupScoped()
{
    for (int group : {1, 2})
    {
        StateMachineFixture machine;
        machine.volumes.dose.setTarget(Preset(Event::LEFT_SINGLE_ESPRESSO), DoseMode::Volumetric, 9, false);
        machine.volumes.dose.setTarget(Preset(Event::RIGHT_DOUBLE_ESPRESSO), DoseMode::Volumetric, 15, false);
        const auto owner = group == 1 ? ProgrammingTarget::GROUP_ONE : ProgrammingTarget::GROUP_TWO;
        machine.selectProgramming(group);
        require(machine.state.programming.keypad() == owner,
                "holding Continuous reserves only that group before selecting any dose");
        machine.tick(group == 2 ? Event::LEFT_DOUBLE_ESPRESSO : Event::NONE,
                     group == 1 ? Event::LEFT_DOUBLE_ESPRESSO : Event::NONE);
        require(!machine.state.groupOne.open() && !machine.state.groupTwo.open() &&
                    machine.state.programming.keypad() == owner,
                "an unset dose on the other group cannot select or start learning");
        machine.tick(group == 2 ? Event::CONTINUOUS : Event::NONE,
                     group == 1 ? Event::CONTINUOUS : Event::NONE);
        machine.tick(group == 2 ? Event::CONTINUOUS_HELD : Event::NONE,
                     group == 1 ? Event::CONTINUOUS_HELD : Event::NONE);
        require(machine.state.programming.keypad() == owner &&
                    (group == 1 ? machine.state.groupTwo.open() : machine.state.groupOne.open()),
                "other group's Continuous remains normal and its hold cannot take ownership");
        machine.tick(group == 2 ? Event::CONTINUOUS : Event::NONE,
                     group == 1 ? Event::CONTINUOUS : Event::NONE);
        require(machine.state.programming.keypad() == owner,
                "stopping the other group must not cancel the waiting programming owner");
        machine.tick(group == 1 ? Event::RIGHT_DOUBLE_ESPRESSO : Event::LEFT_SINGLE_ESPRESSO,
                     group == 2 ? Event::RIGHT_DOUBLE_ESPRESSO : Event::LEFT_SINGLE_ESPRESSO);
        machine.pulses(group, 17);
        machine.pulses(3 - group, 9);
        machine.tick();
        require((group == 1 ? machine.state.groupOne.open() : machine.state.groupTwo.open()) &&
                    !(group == 1 ? machine.state.groupTwo.open() : machine.state.groupOne.open()),
                "only the armed group learns beyond its old dose; other group keeps normal dose stop");
        machine.tick(group == 1 ? Event::CONTINUOUS : Event::NONE,
                     group == 2 ? Event::CONTINUOUS : Event::NONE);
        require(machine.state.programming.keypad() == ProgrammingTarget::NONE &&
                    pulseTarget(machine.volumes, Event::RIGHT_DOUBLE_ESPRESSO) == 17 &&
                    pulseTarget(machine.volumes, Event::LEFT_SINGLE_ESPRESSO) == 9,
                "only the owner's Continuous saves its selected shared dose");
        machine.tick(group == 2 ? Event::RIGHT_DOUBLE_ESPRESSO : Event::NONE,
                     group == 1 ? Event::RIGHT_DOUBLE_ESPRESSO : Event::NONE);
        machine.pulses(3 - group, 16);
        machine.tick();
        require(group == 1 ? machine.state.groupTwo.open() : machine.state.groupOne.open(),
                "other group uses the newly programmed shared pulse value");
        machine.pulses(3 - group, 1);
        machine.tick();
        require(!machine.state.groupOne.open() && !machine.state.groupTwo.open(),
                "shared dose stops at seventeen pulses on the other group");
    }
}

void teaAndGroupProgrammingAreExclusive()
{
    for (int group : activeGroups)
        for (bool learning : {false, true})
        {
            StateMachineFixture machine;
            machine.volumes.dose.setTarget(Preset(Event::LEFT_SINGLE_ESPRESSO), DoseMode::Volumetric, 5, false);
            machine.volumes.writeTeaWaterSetting(3000);
            machine.selectProgramming(group);
            const auto owner = group == 1 ? ProgrammingTarget::GROUP_ONE : ProgrammingTarget::GROUP_TWO;
            if (learning)
            {
                machine.tick(group == 1 ? Event::LEFT_SINGLE_ESPRESSO : Event::NONE,
                             group == 2 ? Event::LEFT_SINGLE_ESPRESSO : Event::NONE);
                machine.pulses(group, 2);
            }
            machine.tick(Event::NONE, Event::NONE, true);
            machine.tick(Event::NONE, Event::NONE, false, 2000, true);
            require(machine.state.programming.keypad() == owner && machine.state.outputs().tea,
                    "Tea hold cannot steal a waiting or learning group's programming session");
            machine.tick(Event::NONE, Event::NONE, false, 1000);
            require(!machine.state.outputs().tea && machine.volumes.getTeaWaterSetting() == 3000 &&
                        machine.state.programming.keypad() == owner,
                    "Tea remains normally timed while a group owns programming");
            machine.tick(group == 1 ? Event::CONTINUOUS : Event::NONE,
                         group == 2 ? Event::CONTINUOUS : Event::NONE);
            require(machine.state.programming.keypad() == ProgrammingTarget::NONE &&
                        pulseTarget(machine.volumes, Event::LEFT_SINGLE_ESPRESSO) == (learning ? 2 : 5),
                    "only the group's stop cancels selection or saves its learning dose");
        }

    for (bool learning : {false, true})
    {
        StateMachineFixture machine;
        machine.volumes.dose.setTarget(Preset(Event::LEFT_SINGLE_ESPRESSO), DoseMode::Volumetric, 5, false);
        machine.volumes.writeTeaWaterSetting(3000);
        machine.tick(Event::NONE, Event::NONE, false, 2000, true);
        if (learning)
            machine.tick(Event::NONE, Event::NONE, true);
        machine.tick(Event::CONTINUOUS, Event::CONTINUOUS);
        machine.tick(Event::CONTINUOUS_HELD, Event::CONTINUOUS_HELD);
        require(machine.state.programming.keypad() == ProgrammingTarget::TEA &&
                    machine.state.groupOne.open() &&
                    machine.state.groupTwo.open() == machineConfig.groupTwoActive &&
                    machine.state.outputs().tea == learning,
                "neither group hold can steal waiting or learning Tea programming");
        machine.tick(Event::CONTINUOUS, Event::CONTINUOUS);
        require(machine.state.programming.keypad() == ProgrammingTarget::TEA &&
                    pulseTarget(machine.volumes, Event::LEFT_SINGLE_ESPRESSO) == 5,
                "normal group stops cannot cancel Tea programming or save a dose");
        if (!learning)
            machine.tick(Event::NONE, Event::NONE, true);
        machine.tick(Event::NONE, Event::NONE, true, 4100);
        require(machine.state.programming.keypad() == ProgrammingTarget::NONE &&
                    !machine.state.outputs().tea &&
                    machine.volumes.getTeaWaterSetting() == (learning ? 4250 : 4100),
                "Tea can save and release ownership after competing group holds");
        const int lastGroup = activeGroups[std::size(activeGroups) - 1];
        machine.selectProgramming(lastGroup);
        machine.tick(lastGroup == 1 ? Event::CONTINUOUS : Event::NONE,
                     lastGroup == 2 ? Event::CONTINUOUS : Event::NONE);
        require(machine.state.programming.keypad() == ProgrammingTarget::NONE,
                "a completed Tea session does not block later group programming");
    }
}

void setUp() {}
void tearDown() {}

// Let C++ fixtures unwind before reporting a failure to the C runner.
template<void (*scenario)()> void unityScenario()
{
    try
    {
        scenario();
    }
    catch (const std::exception &error)
    {
        TEST_FAIL_MESSAGE(error.what());
    }
}

#define SCENARIO(name) UnityDefaultTestRun(unityScenario<name>, #name, __LINE__)
int main(int argc, char **argv)
{
    UNITY_BEGIN();
    if (argc == 2 && std::string_view(argv[1]) == "--acceptance")
    {
        SCENARIO(testIntegratedAcceptance);
        return UNITY_END();
    }
    if (argc == 2 && std::string_view(argv[1]) == "--acceptance-weight")
    {
        SCENARIO(testWeightUpgradeAcceptance);
        return UNITY_END();
    }
    SCENARIO(testFirmwareBoot);
    SCENARIO(diagnosticJournal);
    SCENARIO(diagnosticJournalRecovery);
    SCENARIO(usageDispensing);
    SCENARIO(usageBatchAndResets);
    SCENARIO(usageRecovery);
    SCENARIO(usageLoadRetry);
    SCENARIO(usageWeightOutcomes);
    SCENARIO(usageConcurrentOperations);
    SCENARIO(bleTelemetry);
    SCENARIO(settingsKeyMapping);
    SCENARIO(settingsInvalidAndLoadFailure);
    SCENARIO(persistencePowerCuts);
    SCENARIO(doseMarkerFaults);
    SCENARIO(doseSnapshotValidation);
    SCENARIO(unconfirmedModeCommit);
    SCENARIO(doseRecoveryAndRepair);
    SCENARIO(teaAndCalibrationRecovery);
    SCENARIO(corruptStorageIsIsolated);
    SCENARIO(cleaningSettings);
    SCENARIO(cleaningPausedRecovery);
    SCENARIO(cleaningTiming);
    SCENARIO(cleaningReminders);
    SCENARIO(cleaningLoadRetry);
    SCENARIO(standaloneDeviceDrivers);
    if constexpr (GROUP_TWO_ACTIVE) // Interaction between two groups.
        SCENARIO(programmingIsGroupScoped);
    SCENARIO(failedStoragePreservesSettings);
    if constexpr (GROUP_TWO_ACTIVE) // Interaction between two groups.
        SCENARIO(programmingDoesNotCaptureOtherDrinks);
    SCENARIO(programmingCancelPreservesLastDose);
    SCENARIO(stopWinsOverBackflush);
    if constexpr (GROUP_TWO_ACTIVE) // Interaction between two groups.
        SCENARIO(normalDosesAndBoilerStillStop);
    SCENARIO(extractionNoPulseLimit);
    SCENARIO(backflushRemainsBoundedWithoutFlow);
    SCENARIO(shotHistory);
    SCENARIO(machineProtocol);
    SCENARIO(flashWritesWaitForClosedValves);
    SCENARIO(rollingCorrection);
    SCENARIO(correctionPersistence);
    SCENARIO(correctionWriteFaults);
    SCENARIO(correctionPowerCuts);
    SCENARIO(correctionSettlementDuringEdits);
    SCENARIO(correctionInvalidation);
    SCENARIO(calibration);
    SCENARIO(weightShotRecords);
    SCENARIO(confirmedDoseChanges);
    if constexpr (GROUP_TWO_ACTIVE) // Interaction between two groups.
        SCENARIO(weightSessionsAreGroupScoped);
    SCENARIO(weightDoses);
    SCENARIO(weightProgramming);
    SCENARIO(timedWeightProgramming);
    SCENARIO(timedWeightCancel);
    SCENARIO(timedWeightAmbiguousWrite);
    if constexpr (GROUP_TWO_ACTIVE) // Interaction between two groups.
        SCENARIO(programResultBlocksItsGroup);
    SCENARIO(doseContracts);
    SCENARIO(continuousAndOwnership);
    SCENARIO(programmingContracts);
    SCENARIO(backflushContracts);
    SCENARIO(prolongedGroupExtractions);
    SCENARIO(pulseBoundaryContracts);
    SCENARIO(backflushExtractionRollover);
    SCENARIO(backflushPauseRollover);
    SCENARIO(boilerSamplingAndOverfill);
    SCENARIO(boilerFillingHasNoDeadline);
    SCENARIO(firmwareUpdateNeedsSettledMachine);
    SCENARIO(firmwareUpdateKeepsBoilerFilled);
    SCENARIO(firmwareUpdateEntry);
    SCENARIO(firmwareUpdateTransfer);
    SCENARIO(firmwareUpdateRejections);
    SCENARIO(firmwareReleaseSelection);
    SCENARIO(firmwareReleaseAssetPair);
    SCENARIO(firmwareReleaseInstalledVersion);
    SCENARIO(haFirmwareDiscovery);
    SCENARIO(haFirmwareSchedule);
    SCENARIO(haFirmwareInstall);
    SCENARIO(teaNormalOperation);
    SCENARIO(teaProgramming);
    SCENARIO(teaNormalRollover);
    SCENARIO(teaLearningRollover);
    SCENARIO(runButtonEventTests);
    SCENARIO(runInputOutputTests);
    SCENARIO(outputStateMatrix);
    SCENARIO(boundedTransitionMatrix);
    if constexpr (GROUP_TWO_ACTIVE) // Interaction between two groups.
        SCENARIO(simultaneousProgrammingHasOneOwner);
    SCENARIO(teaAndGroupProgrammingAreExclusive);
    return UNITY_END();
}
