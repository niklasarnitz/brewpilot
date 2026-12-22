#include "StateMachineFixture.h"
#include "Scenarios.h"
#include "input/GroupHeadButtonHandler.h"
#include "storage/Diagnostics.h"
#include <esp_system.h>

namespace
{
struct Machine : StateMachineFixture
{
    Machine()
    {
        volumes.dose.setTarget(Preset(Event::LEFT_SINGLE_ESPRESSO), DoseMode::Volumetric, 7, false);
        volumes.dose.setTarget(Preset(Event::RIGHT_DOUBLE_ESPRESSO), DoseMode::Volumetric, 13, false);
        volumes.tea.setDuration(3000, false);
    }
};
} // namespace

void failedStoragePreservesSettings()
{
    using diagnostics::Code;
    using diagnostics::journal;
    using diagnostics::Setting;
    using diagnostics::Severity;
    using diagnostics::Source;
    Machine machine;
    journal.begin(machine.preferences, ESP_RST_POWERON, "test");
    const auto &log = journal.entries();
    for (bool failOpen : {true, false})
    {
        testFailOpen = failOpen;
        testFailWrite = !failOpen;
        require(machine.volumes.dose.setTarget(Preset(Event::LEFT_SINGLE_ESPRESSO), DoseMode::Volumetric, 19, false) != CommandResult::Ok,
                "dose write failure must be reported to its caller");
        require(machine.volumes.tea.setDuration(7000, false) != CommandResult::Ok, "tea write failure must be reported to its caller");
        require(pulseTarget(machine.volumes, Event::LEFT_SINGLE_ESPRESSO) == 7,
                "failed NVS write must preserve the active dose");
        require(machine.volumes.tea.duration() == 3000,
                "failed NVS write must preserve the active tea duration");
    }
    testFailOpen = testFailWrite = false;
    require(machine.volumes.dose.setTarget(Preset(Event::LEFT_SINGLE_ESPRESSO), DoseMode::Volumetric, 0, false) != CommandResult::Ok, "zero pulses must not erase a dose");
    require(machine.volumes.tea.setDuration(0, false) != CommandResult::Ok, "zero duration must not erase tea setting");
    require(machine.volumes.dose.setTarget(Preset(Event::LEFT_SINGLE_ESPRESSO), DoseMode::Volumetric, 19, false) == CommandResult::Ok, "valid dose must save");
    require(machine.volumes.tea.setDuration(7000, false) == CommandResult::Ok, "valid tea duration must save");
    PreferenceHelper rebootPreferences;
    MachineSettings rebootVolumes{rebootPreferences};
    rebootVolumes.setup();
    require(pulseTarget(rebootVolumes, Event::LEFT_SINGLE_ESPRESSO) == 19,
            "successful dose must survive reboot");
    require(rebootVolumes.tea.duration() == 7000, "successful tea duration must survive reboot");

    require(log.size == 4, "only the two dose and two tea storage failures are recorded");
    for (unsigned i = 0; i < log.size; ++i)
    {
        const auto &event = log.events[i];
        require(event.code == Code::SettingsWrite && event.severity == Severity::Error && event.source == Source::Storage &&
                    event.context == uint8_t(i % 2 ? Setting::Tea : Setting::Doses),
                "settings storage failures identify the affected setting");
    }
    testFailAckKey = "T_M";
    require(machine.volumes.tea.setDuration(4500, false) != CommandResult::Ok && machine.volumes.tea.duration() == 7000,
            "an unacknowledged write reports failure without applying the value in RAM");
    testFailAckKey.clear();
    rebootVolumes.setup();
    require(rebootVolumes.tea.duration() == 4500, "an unacknowledged write can still survive reboot");
    require(log.size == 5 && log.events[4].code == Code::SettingsWrite && log.events[4].context == uint8_t(Setting::Tea),
            "an unacknowledged write records a settings error even when the value reaches storage");

    const struct { PreferenceKey key; const char *name; Setting setting; } scalars[] = {
        {PreferenceKey::TeaWaterMilliseconds, "T_M", Setting::Tea},
        {PreferenceKey::PulsesPerLitreGroupOne, "FM_PPL_1", Setting::CalibrationOne},
        {PreferenceKey::PulsesPerLitreGroupTwo, "FM_PPL_2", Setting::CalibrationTwo},
    };
    for (const auto &[key, name, setting] : scalars)
    {
        require(machine.preferences.setULong(key, 37) && testStorage.at(name) == 37, "seed the scalar NVS key");
        const auto before = log.size;
        testFailWriteKey = name;
        const bool saved = machine.preferences.setULong(key, 92);
        testFailWriteKey.clear();
        require(!saved && testStorage.at(name) == 37, "a failed scalar write preserves the saved value");
        require(log.size == before + 1 && log.events[before].code == Code::SettingsWrite &&
                    log.events[before].context == uint8_t(setting), name);
    }
}

void programmingDoesNotCaptureOtherDrinks()
{
    {
        Machine machine;
        machine.tick(Event::NONE, Event::LEFT_SINGLE_ESPRESSO);
        machine.selectProgramming();
        machine.pulses(2, 3);
        machine.tick(Event::NONE, Event::CONTINUOUS);
        machine.tick(Event::RIGHT_DOUBLE_ESPRESSO);
        machine.pulses(1, 17);
        machine.tick();
        require(machine.state.groupOne.open(), "stopping an existing drink must not cancel programming selection");
        machine.tick(Event::CONTINUOUS);
        require(pulseTarget(machine.volumes, Event::RIGHT_DOUBLE_ESPRESSO) == 17,
                "selection must survive an unrelated stop");
    }
    Machine machine;
    machine.tick(Event::NONE, Event::LEFT_SINGLE_ESPRESSO, true);
    machine.selectProgramming();
    machine.pulses(2, 7);
    machine.tick(Event::NONE, Event::NONE, false, 1000);
    require(!machine.state.groupTwo.open(), "other group must stop at its dose while selecting programming");
    require(!machine.state.outputs().tea, "existing tea must retain its time limit while selecting programming");

    machine.tick(Event::RIGHT_DOUBLE_ESPRESSO, Event::LEFT_SINGLE_ESPRESSO, true);
    machine.pulses(1, 17);
    machine.pulses(2, 3);
    machine.tick(Event::NONE, Event::CONTINUOUS);
    require(pulseTarget(machine.volumes, Event::LEFT_SINGLE_ESPRESSO) == 7,
            "stopping another group must not overwrite its dose");
    machine.tick(Event::NONE, Event::NONE, false, 3000);
    require(machine.state.groupOne.open(), "learning group must stay active beyond its old pulse target");
    require(!machine.state.outputs().tea, "tea must retain its limit during group learning");
    machine.tick(Event::CONTINUOUS);
    require(pulseTarget(machine.volumes, Event::RIGHT_DOUBLE_ESPRESSO) == 17,
            "only the selected dose must be learned");

    machine.selectProgramming(2);
    machine.tick(Event::NONE, Event::LEFT_SINGLE_ESPRESSO);
    machine.pulses(2, 11);
    machine.tick();
    require(machine.state.groupTwo.open(), "group two can own a learning extraction");
    machine.tick(Event::NONE, Event::CONTINUOUS);
    require(pulseTarget(machine.volumes, Event::LEFT_SINGLE_ESPRESSO) == 11,
            "group two must save its own learned dose");

    machine.tick(Event::NONE, Event::NONE, false, 2000, true);
    machine.tick(Event::NONE, Event::NONE, true);
    machine.tick(Event::RIGHT_DOUBLE_ESPRESSO);
    machine.pulses(1, 17);
    machine.tick(Event::NONE, Event::NONE, false, 4000);
    require(!machine.state.groupOne.open(), "group dose must finish while tea is learning");
    require(machine.state.outputs().tea, "learning tea must outlast its old duration");
    machine.tick(Event::NONE, Event::NONE, true, 50);
    require(machine.volumes.tea.duration() == 4100, "tea must save only its own duration");
}

void programmingCancelPreservesLastDose()
{
    Machine machine;
    machine.tick(Event::LEFT_SINGLE_ESPRESSO);
    machine.pulses(1, 7);
    machine.tick();
    machine.selectProgramming();
    machine.tick(Event::CONTINUOUS);
    require(!machine.state.groupOne.open(), "cancel before dose selection must not start water");
    machine.tick(Event::CONTINUOUS);
    machine.pulses(1, 3);
    machine.tick(Event::CONTINUOUS);
    require(pulseTarget(machine.volumes, Event::LEFT_SINGLE_ESPRESSO) == 7,
            "canceling selection must not retain a stale programming target");
}

void stopWinsOverBackflush()
{
    Machine machine;
    GroupButtonMatrixState keys{};
    Event event = Event::NONE;
    GroupHeadButtonHandler buttons(keys, event, 1);
    machine.tick(Event::AUTO_BACKFLUSH);
    keys.leftSingleDose = keys.rightDoubleDose = keys.continuous = true;
    buttons.handle(millis(), false);
    machine.tick(event);
    require(!machine.state.groupOne.open(), "simultaneous STOP must cancel backflush");
    buttons.handle(millis(), true);
    machine.tick(event);
    require(!machine.state.groupOne.open(), "held keys must not restart canceled backflush");
    keys.leftSingleDose = keys.rightDoubleDose = false;
    buttons.handle(millis(), true);
    keys.leftSingleDose = keys.rightDoubleDose = true;
    buttons.handle(millis(), true);
    machine.tick(event);
    require(!machine.state.groupOne.open(), "combo must not restart water while STOP remains held");
}

void normalDosesAndBoilerStillStop()
{
    Machine machine;
    machine.pulses(1, 20); // Idle flow must not count toward the next extraction.
    machine.tick(Event::LEFT_SINGLE_ESPRESSO, Event::RIGHT_DOUBLE_ESPRESSO, true);
    machine.pulses(1, 6);
    machine.pulses(2, 12);
    machine.tick();
    require(machine.state.groupOne.open() && machine.state.groupTwo.open(),
            "both doses must remain active one pulse below their targets");
    machine.pulses(1, 1);
    machine.tick();
    require(!machine.state.groupOne.open() && machine.state.groupTwo.open(),
            "groups must stop independently at their exact pulse targets");
    require((testPins[pins::RELAY_PUMP] == HIGH) != machineConfig.relayConfig.pumpInverted,
            "one finished group must not stop the other group's pump");
    machine.pulses(2, 1);
    machine.tick(Event::NONE, Event::NONE, false, 2899);
    require(!machine.state.groupTwo.open() && machine.state.outputs().tea,
            "tea must still run at 2999 milliseconds");
    machine.tick(Event::NONE, Event::NONE, false, 1);
    require(!machine.state.outputs().tea, "normal tea must stop at its exact duration");

    testProbe = 3000;
    for (int i = 0; i < 50; ++i)
        machine.tick();
    require(machine.state.outputs().fill, "dry boiler must fill normally");
    testProbe = 0;
    for (int i = 0; i < 100; ++i)
        machine.tick();
    require(!machine.state.outputs().fill, "full boiler must stop normally");
}

void extractionNoPulseLimit()
{
    for (uint32_t start : {1u, 0xfffff000u})
        for (Event mode : {Event::NONE, Event::CONTINUOUS, Event::LEFT_SINGLE_ESPRESSO})
        {
            Machine machine;
            testMillis = start;
            const bool learning = mode == Event::NONE;
            const bool limited = mode != Event::CONTINUOUS;
            if (learning)
                machine.selectProgramming();
            machine.tick(learning ? Event::LEFT_SINGLE_ESPRESSO : mode);
            machine.pulses(1, 3); // Fewer than the 7 pulses of the dose.
            machine.tick(Event::NONE, Event::NONE, false, 0);
            const uint32_t began = testMillis;
            const auto valvesOpen = [&] {
                return (testPins[pins::RELAY_GROUP_ONE] == HIGH) != machineConfig.relayConfig.groupOneInverted &&
                       (testPins[pins::RELAY_PUMP] == HIGH) != machineConfig.relayConfig.pumpInverted;
            };
            for (uint32_t elapsed : {9999u, 14999u})
            {
                testMillis = uint32_t(began + elapsed);
                machine.tick(Event::NONE, Event::NONE, false, 0);
                require(machine.state.groupOne.open() && valvesOpen() && !machine.handler.snapshot().one.noFlow,
                        "extraction runs without warning before 15000 ms");
            }
            machine.tick(Event::NONE, Event::NONE, false, 1);
            require(machine.state.groupOne.open() && valvesOpen() && machine.handler.snapshot().one.noFlow == limited,
                    "after 15000 ms only a dose or learning shot warns; all modes keep dispensing");
            for (uint32_t elapsed : {15001u, 119999u, 120000u, 240000u})
            {
                testMillis = uint32_t(began + elapsed);
                machine.tick(Event::NONE, Event::NONE, false, 0);
                require(machine.state.groupOne.open() && valvesOpen() && machine.handler.snapshot().one.noFlow == limited,
                        "the warning holds without imposing an elapsed-time cutoff");
            }
            machine.tick(Event::CONTINUOUS, Event::NONE, false, 0);
            const auto expected = learning ? 3u : 7u;
            require(!machine.state.groupOne.open() && machine.state.programming.keypad() == ProgrammingTarget::NONE &&
                        !machine.handler.snapshot().one.noFlow &&
                        pulseTarget(machine.volumes, Event::LEFT_SINGLE_ESPRESSO) == expected &&
                        testStoredDose(0) == expected,
                    "STOP clears the warning and only learning saves the dose");
        }

    for (uint32_t elapsed : {14999u, 15000u, 15001u})
    {
        Machine machine;
        machine.selectProgramming();
        machine.tick(Event::LEFT_SINGLE_ESPRESSO);
        machine.pulses(1, 3);
        machine.tick(Event::NONE, Event::NONE, false, 0);
        if (elapsed == 14999)
            machine.pulses(1, 1); // A fresh pulse arrives just before STOP.
        machine.tick(Event::CONTINUOUS, Event::NONE, false, elapsed);
        require(!machine.state.groupOne.open() && machine.state.programming.keypad() == ProgrammingTarget::NONE &&
                    (testPins[pins::RELAY_GROUP_ONE] == HIGH) == machineConfig.relayConfig.groupOneInverted &&
                    (testPins[pins::RELAY_PUMP] == HIGH) == machineConfig.relayConfig.pumpInverted,
                "learning STOP immediately closes the valve and pump and releases programming");
        const uint32_t expected = elapsed == 14999 ? 4 : 3;
        require(pulseTarget(machine.volumes, Event::LEFT_SINGLE_ESPRESSO) == expected &&
                    testStoredDose(0) == expected,
                "learning STOP saves the actual pulse count regardless of gaps");
    }
}

void backflushRemainsBoundedWithoutFlow()
{
    Machine machine;
    machine.tick(Event::AUTO_BACKFLUSH);
    for (int cycle = 0; cycle < 5; ++cycle)
    {
        require(machine.state.groupOne.open() && !machine.handler.snapshot().one.noFlow,
                "backflush runs without a no-flow warning");
        machine.tick(Event::NONE, Event::NONE, false, 9999);
        require(machine.state.groupOne.open(), "backflush must last ten seconds without flow");
        machine.tick(Event::NONE, Event::NONE, false, 1);
        require(!machine.state.groupOne.open(), "backflush must stop after ten seconds");
        if (cycle < 4)
            machine.tick(Event::NONE, Event::NONE, false, 5000);
    }
    machine.tick(Event::NONE, Event::NONE, false, 5000);
    require(!machine.state.groupOne.open(), "backflush must finish after five cycles");
}
