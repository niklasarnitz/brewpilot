#include "StateMachineFixture.h"
#include "Scenarios.h"

namespace
{
constexpr Event doses[] = {Event::LEFT_SINGLE_ESPRESSO, Event::LEFT_DOUBLE_ESPRESSO,
                           Event::RIGHT_SINGLE_ESPRESSO, Event::RIGHT_DOUBLE_ESPRESSO};

// Reuse the real persistence and state fixture, but invoke only the public
// group handler API so boiler/tea scheduling cannot hide a group transition.
struct GroupFixture : StateMachineFixture
{
    bool extracting = false;
    Event event = Event::NONE;
    GroupHeadStateHandler group;
    ProgrammingTarget own;

    explicit GroupFixture(int number = 1)
        : group(extracting, number == 1 ? state.groupOneActiveButton : state.groupTwoActiveButton,
                event, volumes, state.programmingTarget, number),
          own(number == 1 ? ProgrammingTarget::GROUP_ONE : ProgrammingTarget::GROUP_TWO) {}

    void step(Event next = Event::NONE, uint32_t elapsed = 0)
    {
        testMillis += elapsed;
        event = next;
        group.handleState();
    }

    void flow(unsigned count)
    {
        while (count--)
            group.flowMeterPulseInterrupt();
    }

    uint32_t tare()
    {
        auto &control = volumes.scale;
        const auto id = control.tareRequest();
        require(id && !extracting, "valve stays closed pending hardware tare");
        require(state.backflushSettingBusy(), "a reserved group blocks settings while taring");
        control.update({scale::Link::Ready, 0, millis(), id});
        step();
        step(Event::NONE, 100);
        require(!extracting, "polling one zero twice is not stable zero");
        control.update({scale::Link::Ready, 1, millis(), id});
        step();
        require(extracting && !control.tareRequest(), "two fresh near-zero reports release water");
        return id;
    }

    void select()
    {
        step(Event::CONTINUOUS);
        require(extracting, "continuous starts extraction before selection");
        step(Event::CONTINUOUS_HELD, 2000);
        require(!extracting && state.programmingTarget == own,
                "held continuous stops water and opens programming selection");
    }
};
constexpr scale::Request brew{1, 42, 1, 10, 0, 105, 1, 240, 0, 232, 3};
constexpr scale::Request program{1, 43, 2, 180, 0, 104, 1, 240, 0, 224, 1};
} // namespace

void scaleSettings()
{
    GroupFixture f;
    auto &control = f.volumes.scale;
    require(control.status()[4] == 0, "flow meter builds default to scale off");
    for (auto index : {0, 2, 3, 10})
    {
        auto invalid = brew;
        invalid[index] = index == 3 ? 0 : 255;
        control.configure(invalid, false, f.preferences);
        require(control.status()[2] == 3, "reject invalid version, mode and targets");
    }
    control.configure(brew, true, f.preferences);
    require(control.status()[2] == 1 && testStorage.empty(), "busy machine rejects settings");
    for (bool failOpen : {true, false})
    {
        testFailOpen = failOpen;
        testFailWrite = !failOpen;
        control.configure(brew, false, f.preferences);
        require(control.status()[2] == 2 && !control.enabled(), "failed save must not apply");
    }
    testFailOpen = testFailWrite = false;
    control.configure(brew, false, f.preferences);
    control.update({scale::Link::Ready, -2, millis()});
    require(control.status() == scale::Status{1,42,0,1,3,0,10,0,105,1,240,0,232,3,254,255,255,255},
            "BLE reports applied targets and signed tenths in little endian");
    const auto saved = control.status();
    auto invalidId = program;
    invalidId[1] = 0;
    control.configure(invalidId, false, f.preferences);
    require(control.status() == saved, "a reserved zero cannot corrupt the previous acknowledgement");
    VolumetricsHelper reboot(f.preferences);
    reboot.setup();
    require(reboot.scale.status()[3] == 1 && reboot.scale.status()[8] == 105, "load mode and targets together");
    f.preferences.open();
    testScaleBytes[0] = 9;
    reboot.scale.load(f.preferences);
    require(reboot.scale.status()[3] == 1, "invalid persisted settings do not replace valid ones");
    f.preferences.close();
}

void weightDoses()
{
    GroupFixture f;
    auto &control = f.volumes.scale;
    control.configure(brew, false, f.preferences);
    f.volumes.writeFlowMeterSetting(doses[1], 1);
    f.step(doses[1]);
    require(!f.extracting, "never fall back to pulses without the scale");
    f.step(Event::CONTINUOUS);
    require(!f.extracting, "continuous cannot bypass required scale");
    uint32_t id = 0;
    auto weight = [&](int value) { control.update({scale::Link::Ready, value, millis(), id}); };
    weight(0);
    f.step(doses[1]);
    f.step(Event::CONTINUOUS);
    require(!control.tareRequest() && !f.extracting, "already zero cannot demonstrate an executed tare");
    weight(1250);
    f.step(Event::CONTINUOUS);
    id = control.tareRequest();
    control.update({scale::Link::Ready, 0, millis(), id, -1000, 0});
    f.step();
    require(!control.owns(1) && !f.extracting, "cup removal aborts even during continuous tare");
    weight(1250);
    f.step(doses[1]);
    id = control.tareRequest();
    weight(0);
    f.step();
    testMillis += 100;
    weight(0);
    ++scale::Sample::generation;
    f.step();
    require(!control.owns(1) && !f.extracting, "disconnect after the second zero prevents water release");
    for (int failure : {0, 1})
    {
        weight(1250);
        f.step(Event::CONTINUOUS);
        id = f.tare();
        f.state.groupOneIsExtracting = true;
        f.volumes.queueLearnedTea(200);
        f.volumes.saveLearnedDose();
        require(!testStorage.count("T_M"), "do not write tea duration during a weight shot");
        if (failure == 0) ++scale::Sample::generation;
        if (failure == 1) testMillis += 1000;
        f.handler.abortUnsafeDose();
        f.actor.loop();
        const auto report = f.handler.snapshot();
        require(!(report.flags & 0x0a) && report.one.button == uint8_t(Event::NONE) && !control.owns(1),
                "interlock abort releases the group and reports idle before the next tick");
        require(testPins[4] == machineConfig.relayConfig.groupOneInverted &&
                    testPins[5] == machineConfig.relayConfig.pumpInverted,
                "a disconnect or timeout before actuation keeps valve and pump off");
        f.extracting = false;
        f.volumes.saveLearnedDose();
        require(testStorage.at("T_M") == 200, "save deferred tea duration after the weight shot");
        testStorage.erase("T_M");
    }
    testMillis = UINT32_MAX - 300;
    weight(1250);
    f.step(doses[1]);
    f.step(Event::AUTO_BACKFLUSH);
    require(!f.extracting && control.owns(1) && f.state.groupOneActiveButton == doses[1],
            "backflush cannot replace a scale dose during tare");
    require(!control.begin(2), "one cup cannot serve two groups");
    control.configure(program, false, f.preferences);
    require(control.status()[2] == 1, "cannot change modes during tare");
    weight(0);
    f.step();
    f.step(Event::NONE, 150);
    require(!f.extracting, "pre-command zero cannot open valve");
    id = control.tareRequest();
    weight(-2);
    f.step();
    weight(2);
    f.step();
    weight(0);
    f.step();
    testMillis += 100;
    control.update({scale::Link::Ready, 0, millis(), id, 0, 50});
    f.step();
    require(!f.extracting, "an intermediate 5 g report interrupts zero stability");
    id = f.tare();
    f.flow(10);
    weight(360);
    f.step(Event::NONE, 500);
    require(f.extracting && control.status()[14] == 104, "36.0 g net is below 36.1 g across rollover");
    control.update({scale::Link::Ready, 360, millis(), id, 360, 361});
    f.step();
    require(!f.extracting, "an intermediate target crossing stops independently of pulses");
    testMillis += 600;
    weight(378);
    testMillis += 900;
    weight(381);
    testMillis += 100;
    control.update({scale::Link::Ready, 381, millis(), id, 380, 381});
    testMillis += 500;
    weight(381);
    f.step(doses[1]);
    id = f.tare();
    weight(350);
    f.step();
    require(f.extracting, "learn half the observed 2 g overshoot, not all");
    weight(351);
    f.step();
    require(!f.extracting, "close at 35.1 g after learning");
    weight(-1000);
    for (int delay : {0, 5000})
    {
        weight(1200);
        f.step(doses[1]);
        id = f.tare();
        weight(350);
        f.step();
        require(f.extracting, "discard implausible end weights");
        weight(351);
        f.step();
        require(!f.extracting, "retain previous correction after invalid reading");
        testMillis += delay;
        weight(delay ? 380 : 402);
        testMillis += 1600;
        weight(380);
    }
    f.step(Event::CONTINUOUS);
    id = f.tare();
    weight(500);
    f.step();
    require(f.extracting, "continuous has no weight target");
    f.step(Event::CONTINUOUS);
    f.step(doses[0]);
    f.step(Event::CONTINUOUS);
    require(!control.tareRequest() && !f.extracting, "stop cancels pending tare");
    f.step(doses[0]);
    testMillis += 3000;
    weight(10);
    f.step();
    require(!control.owns(1) && !f.extracting, "missing zero times out closed");
    weight(1200);
    f.step(doses[2]);
    id = f.tare();
    control.update({scale::Link::Ready, 250, millis(), id, 240, 400});
    f.step();
    require(!f.extracting, "a spike still closes the valve");
    for (int i = 0; i < 3; ++i)
    {
        testMillis += 500;
        weight(250);
    }
    f.step(doses[2]);
    id = f.tare();
    weight(239);
    f.step();
    require(f.extracting, "a spike at cutoff cannot teach a shorter dose");
    f.step(Event::CONTINUOUS);
    for (int failure = 0; failure < 5; ++failure)
    {
        weight(1200);
        f.step(doses[2]);
        id = f.tare();
        if (failure == 0) testMillis += 1000;
        if (failure == 1) control.update({scale::Link::Scanning, 0, millis()});
        if (failure == 2) control.update({scale::Link::Ready, 20, millis(), id, -21, 20});
        if (failure == 3) { testMillis += 90000; weight(1200); }
        if (failure == 4) { id = 0; weight(0); }
        f.step();
        require(!f.extracting, "stale, disconnect, cup removal and timeout stop water");
        if (!failure) require(control.status()[4] == 4, "stale state visible to app");
    }
}

void weightProgramming()
{
    GroupFixture f(2);
    auto &control = f.volumes.scale;
    control.configure(program, false, f.preferences);
    f.volumes.writeFlowMeterSetting(doses[0], 4);
    f.select();
    control.update({scale::Link::Ready, 50, millis()});
    f.step(doses[0]);
    f.volumes.queueLearnedTea(300);
    f.volumes.saveLearnedDose();
    f.actor.loop();
    require(!testStorage.count("T_M") && !control.permitsWater(2), "group two tare defers tea writes and water");
    const auto tare = f.tare();
    require(control.permitsWater(2), "fresh tare permits group two to start");
    control.update({scale::Link::Ready, 0, millis(), tare - 1});
    require(!control.permitsWater(2), "a sample from the previous tare must revoke permission");
    f.step();
    f.volumes.saveLearnedDose();
    require(testStorage.at("T_M") == 300, "release the deferred write when group two stops");
    for (int pulses : {0, 2, 3, 6, 9})
    {
        f.select();
        control.update({scale::Link::Ready, 50, millis()});
        f.step(doses[0]);
        f.flow(3);
        const auto id = f.tare();
        f.flow(pulses);
        f.step();
        require(f.extracting, "ignore old dose while learning");
        if (pulses == 2)
            control.update({scale::Link::Ready, 20, millis(), id, 20, 400});
        else if (pulses == 3)
            control.update({scale::Link::Ready, 20, millis(), id, 20, 181});
        else
            control.update({scale::Link::Ready, 181, millis(), id});
        f.step(pulses == 6 ? Event::CONTINUOUS : Event::NONE);
        require(!f.extracting && f.volumes.getFlowMeterSetting(doses[0]) == 4,
                "stop before committing the new pulse count");
        f.volumes.saveLearnedDose();
        require(!f.extracting && f.volumes.getFlowMeterSetting(doses[0]) == (pulses == 9 ? 9u : 4u),
                "save only successful nonzero learning, manual stop wins");
    }
    control.update({scale::Link::Scanning, 0, millis()});
    f.step(doses[0]);
    f.flow(8);
    f.step();
    require(f.extracting, "regular doses work offline after programming");
    f.flow(1);
    f.step();
    require(!f.extracting, "learned pulse count stops regular dose");
}

void doseContracts()
{
    for (int number : {1, 2})
        for (Event dose : doses)
        {
            GroupFixture f(number);
            f.step();
            f.step(Event::CONTINUOUS_HELD);
            f.step(dose);
            require(!f.extracting, "unset doses and idle held events must not start water");
            require(f.volumes.writeFlowMeterSetting(dose, 7), "seed dose");
            f.flow(20);
            f.step(dose);
            require(f.extracting, "configured dose starts");
            f.step(Event::CONTINUOUS_HELD);
            require(f.extracting && f.state.programmingTarget == ProgrammingTarget::NONE,
                    "held during a volumetric dose does not select programming");
            f.flow(6);
            f.step();
            require(f.extracting, "dose remains active one pulse below its target");
            f.flow(1);
            f.step();
            require(!f.extracting, "dose stops at its exact target, excluding idle pulses");
            f.flow(30);
            f.step(dose);
            f.flow(9);
            f.step(dose);
            require(!f.extracting, "overshoot stops without restarting on a dose event");
            f.step(dose);
            f.flow(2);
            f.step(Event::CONTINUOUS);
            require(!f.extracting && f.volumes.getFlowMeterSetting(dose) == 7,
                    "manual cancellation must retain the dose");
        }
}

void continuousAndOwnership()
{
    GroupFixture f;
    f.step(Event::CONTINUOUS);
    f.flow(100);
    f.step(Event::LEFT_SINGLE_ESPRESSO);
    require(f.extracting, "dose events do not replace an active continuous extraction");
    f.step(Event::CONTINUOUS);
    require(!f.extracting, "second continuous event stops");
    f.select();
    f.step(Event::CONTINUOUS_HELD);
    require(!f.extracting, "held alone cannot choose a dose");
    f.step(Event::AUTO_BACKFLUSH);
    require(!f.extracting && f.state.programmingTarget == f.own,
            "backflush is blocked during selection");
    f.step(Event::CONTINUOUS);
    require(!f.extracting && f.state.programmingTarget == ProgrammingTarget::NONE,
            "continuous cancels idle selection without starting water");

    for (ProgrammingTarget other : {ProgrammingTarget::GROUP_TWO, ProgrammingTarget::TEA})
    {
        f.state.programmingTarget = other;
        f.step(Event::AUTO_BACKFLUSH);
        require(!f.extracting, "backflush cannot take another programming owner");
        f.step(Event::CONTINUOUS);
        f.step(Event::CONTINUOUS_HELD);
        require(f.extracting && f.state.programmingTarget == other,
                "held continuous cannot take another programming owner");
        f.group.stop();
        require(!f.extracting && f.state.programmingTarget == other,
                "public stop preserves another owner's programming");
        require(f.volumes.writeFlowMeterSetting(doses[0], 3), "seed other-owner dose");
        f.step(doses[0]);
        f.flow(3);
        f.step();
        require(!f.extracting && f.state.programmingTarget == other,
                "normal dose finishes independently of another programming owner");
    }
    f.state.programmingTarget = ProgrammingTarget::NONE;
    f.step(Event::CONTINUOUS);
    f.state.programmingTarget = ProgrammingTarget::GROUP_TWO;
    f.step(Event::CONTINUOUS);
    require(!f.extracting && f.state.programmingTarget == ProgrammingTarget::GROUP_TWO,
            "stopping existing water must not cancel another group's selection");
}

void programmingContracts()
{
    for (int number : {1, 2})
        for (Event dose : doses)
        {
            GroupFixture f(number);
            f.select();
            f.flow(20);
            f.step(dose);
            require(f.extracting && f.state.programmingTarget == f.own,
                    "unset dose can acquire programming ownership");
            f.flow(11);
            f.step(Event::CONTINUOUS_HELD);
            require(f.extracting && f.state.programmingTarget == f.own,
                    "learning ignores old target and held continuous");
            f.step(Event::CONTINUOUS);
            f.volumes.saveLearnedDose(); // The loop saves after the valve has closed.
            require(!f.extracting && f.state.programmingTarget == ProgrammingTarget::NONE,
                    "save ends learning and releases ownership");
            require(f.volumes.getFlowMeterSetting(dose) == 11,
                    "learning saves only pulses since the selected dose began");
            PreferenceHelper rebootPreferences;
            VolumetricsHelper reboot{rebootPreferences};
            reboot.setup();
            require(reboot.getFlowMeterSetting(dose) == 11, "learned dose survives reload");
            for (Event untouched : doses)
                if (untouched != dose)
                    require(reboot.getFlowMeterSetting(untouched) == 0, "save changes only selected dose");

            f.select();
            f.step(dose);
            f.flow(14);
            f.step();
            require(f.extracting, "learning outlasts the previously saved target");
            f.group.stop();
            require(!f.extracting && f.state.programmingTarget == ProgrammingTarget::NONE &&
                        f.volumes.getFlowMeterSetting(dose) == 11,
                    "public stop aborts learning without saving");

            for (int failure : {0, 1})
            {
                f.select();
                f.step(dose);
                if (failure != 0)
                    f.flow(19);
                testFailOpen = failure == 1;
                testFailWrite = failure == 2;
                f.step(Event::CONTINUOUS);
                require(!f.extracting && f.state.programmingTarget == ProgrammingTarget::NONE &&
                            f.volumes.getFlowMeterSetting(dose) == 11,
                        "zero pulses and storage failures exit learning but preserve old dose");
                testFailOpen = testFailWrite = false;
            }
        }
}

void backflushContracts()
{
    GroupFixture f;
    f.step(Event::AUTO_BACKFLUSH);
    for (int cycle = 1; cycle <= 5; ++cycle)
    {
        require(f.extracting, "backflush starts every extraction phase");
        f.step(Event::CONTINUOUS_HELD, 9999);
        require(f.extracting && f.state.programmingTarget == ProgrammingTarget::NONE,
                "backflush has priority over held programming");
        f.step(Event::LEFT_SINGLE_ESPRESSO, 1);
        require(!f.extracting, "backflush extraction ends at ten seconds");
        if (cycle < 5)
        {
            f.step(Event::AUTO_BACKFLUSH, 4999);
            require(!f.extracting, "backflush pause remains off before five seconds");
            f.step(Event::NONE, 1);
            require(f.extracting, "backflush pause ends at five seconds");
        }
    }
    f.step(Event::NONE, 5000);
    require(!f.extracting, "fifth backflush extraction ends the sequence");
    f.step(Event::CONTINUOUS);
    require(f.extracting, "ordinary operation resumes after completed backflush");
    f.group.stop();

    for (bool pause : {false, true})
        for (bool publicStop : {false, true})
        {
            f.step(Event::AUTO_BACKFLUSH);
            if (pause)
                f.step(Event::NONE, 10000);
            if (publicStop)
                f.group.stop();
            else
                f.step(Event::CONTINUOUS);
            f.step(Event::NONE, 20000);
            require(!f.extracting, "stop cancels both phases permanently");
        }

    f.step(Event::CONTINUOUS);
    f.step(Event::AUTO_BACKFLUSH);
    f.step(Event::NONE, 10000);
    require(!f.extracting, "backflush can replace a normal extraction");
    f.state.programmingTarget = ProgrammingTarget::GROUP_TWO;
    f.step(Event::CONTINUOUS);
    f.step(Event::NONE, 5000);
    require(!f.extracting && f.state.programmingTarget == ProgrammingTarget::GROUP_TWO,
            "backflush cancellation preserves another group's programming selection");
    f.step(Event::CONTINUOUS);
    require(f.state.programmingTarget == ProgrammingTarget::GROUP_TWO && f.extracting,
            "subsequent continuous starts normally without canceling another group's selection");
    f.group.stop();
}

void pulseBoundaryContracts()
{
    for (int number : {1, 2})
        for (Event dose : doses)
        {
            GroupFixture f(number);
            require(f.volumes.writeFlowMeterSetting(dose, 2), "seed two-pulse dose");
            f.flow(1); // Immediately before start: excluded by the start snapshot.
            f.step(dose);
            f.flow(1); // Immediately after start: included without a clock tick.
            f.step();
            require(f.extracting, "pre-start pulse excluded; post-start pulse below target");
            f.flow(1);
            f.step(Event::CONTINUOUS);
            require(!f.extracting && f.volumes.getFlowMeterSetting(dose) == 2,
                    "last pulse with normal STOP stops without changing the dose");

            require(f.volumes.writeFlowMeterSetting(dose, 5), "seed distinct prior learning dose");
            f.select();
            f.flow(1);
            f.step(dose);
            f.flow(1);
            f.step();
            require(f.extracting, "post-start pulse leaves learning active");
            f.flow(1); // Final pulse and save are processed in the same loop.
            f.step(Event::CONTINUOUS);
            f.volumes.saveLearnedDose(); // The loop saves after the valve has closed.
            require(!f.extracting && f.state.programmingTarget == ProgrammingTarget::NONE &&
                        f.volumes.getFlowMeterSetting(dose) == 2,
                    "learning save includes final pulse and excludes pre-start pulse");
            PreferenceHelper rebootPreferences;
            VolumetricsHelper reboot{rebootPreferences};
            reboot.setup();
            require(reboot.getFlowMeterSetting(dose) == 2, "boundary dose survives reload");
            f.flow(7);
            f.step();
            f.flow(1);
            f.step(dose);
            f.step();
            require(f.extracting, "idle pulses after save cannot complete the next dose");
            f.flow(1);
            f.step();
            require(f.extracting, "next dose still needs its own second pulse");
            f.flow(1);
            f.step();
            require(!f.extracting, "next dose stops at its own exact pulse count");
        }
}

namespace
{
void backflushRollover(bool wrapDuringPause)
{
    for (int number : {1, 2})
    {
        GroupFixture f(number);
        // Wrap 2000ms into extraction or pause, never at a phase transition.
        testMillis = wrapDuringPause ? 0xffffd120u : 0xfffff830u;
        f.step(Event::AUTO_BACKFLUSH);
        auto checkPhase = [&](uint32_t duration, bool active, bool crossesWrap, int cycle)
        {
            const uint32_t phaseStart = testMillis;
            for (uint32_t elapsed : {1999u, 2000u, 2001u, duration - 1, duration})
            {
                if (!crossesWrap && elapsed < duration - 1)
                    continue;
                testMillis = uint32_t(phaseStart + elapsed);
                f.step();
                const bool expected = elapsed < duration ? active : (!active && cycle < 5);
                if (f.extracting != expected)
                    throw std::runtime_error("backflush group=" + std::to_string(number) +
                                             " cycle=" + std::to_string(cycle) +
                                             " phase=" + (active ? "extract" : "pause") +
                                             " elapsed=" + std::to_string(elapsed) +
                                             " expected active=" + std::to_string(expected) +
                                             " actual=" + std::to_string(f.extracting));
            }
        };
        for (int cycle = 1; cycle <= 5; ++cycle)
        {
            require(f.extracting, "rollover backflush starts each of five extractions");
            checkPhase(10000, true, cycle == 1 && !wrapDuringPause, cycle);
            if (cycle < 5)
                checkPhase(5000, false, cycle == 1 && wrapDuringPause, cycle);
        }
        f.step(Event::NONE, 5000);
        require(!f.extracting, "rollover backflush ends after fifth extraction");
        f.step(Event::CONTINUOUS);
        require(f.extracting, "normal operation resumes after rollover backflush");
        f.group.stop();
    }
}
} // namespace

void backflushExtractionRollover() { backflushRollover(false); }
void backflushPauseRollover() { backflushRollover(true); }

namespace
{
void prolongedExtractionContracts(int number)
{
    for (uint32_t start : {1u, 0xfffff000u})
    {
        GroupFixture f(number);
        testMillis = start;
        require(f.volumes.writeFlowMeterSetting(doses[0], 7), "seed missing-pulse dose");
        for (Event mode : {Event::CONTINUOUS, doses[0]})
        {
            f.step(mode);
            f.step(Event::NONE, 9999);
            require(f.extracting, "missing initial pulses leave extraction active before ten seconds");
            f.step(Event::NONE, 1);
            require(f.extracting, "missing initial pulses do not stop extraction at ten seconds");
            f.step(Event::NONE, 1);
            require(f.extracting, "missing initial pulses do not stop extraction after ten seconds");
            f.flow(1);
            f.step();
            f.step(Event::NONE, 9999);
            require(f.extracting, "stalled flow leaves extraction active before ten seconds");
            f.step(Event::NONE, 1);
            require(f.extracting, "stalled flow does not stop extraction at ten seconds");
            f.step(Event::NONE, 1);
            require(f.extracting, "stalled flow does not stop extraction after ten seconds");
            f.step(Event::CONTINUOUS);
            require(!f.extracting && f.volumes.getFlowMeterSetting(doses[0]) == 7,
                    "manual stop still ends extraction without changing the dose");
        }
        for (bool learning : {false, true})
        {
            require(f.volumes.writeFlowMeterSetting(doses[0], 7), "seed safety dose");
            if (learning)
            {
                f.select();
                f.step(doses[0]);
            }
            else
                f.step(Event::CONTINUOUS);
            for (int second = 1; second <= 119; ++second)
            {
                f.flow(1);
                f.step(Event::NONE, 1000);
            }
            f.step(Event::NONE, 999);
            require(f.extracting, "flowing extraction survives until 119999 milliseconds");
            f.flow(1);
            f.step(Event::NONE, 1);
            require(f.extracting, "flowing extraction has no cutoff at 120000 milliseconds");
            f.step(Event::NONE, 120000);
            require(f.extracting, "flowing extraction has no cutoff beyond two minutes");
            f.step(Event::CONTINUOUS);
            f.volumes.saveLearnedDose(); // The loop saves after the valve has closed.
            require(!f.extracting && f.state.programmingTarget == ProgrammingTarget::NONE,
                    "manual stop ends prolonged extraction");
            require(f.volumes.getFlowMeterSetting(doses[0]) == (learning ? 120 : 7),
                    "only learning saves the pulse count after prolonged extraction");
        }
        f.select();
        f.step(doses[0]);
        f.flow(2);
        f.step();
        f.step(Event::NONE, 10001);
        require(f.extracting && f.state.programmingTarget == f.own,
                "stalled flow does not abort a learning extraction");
        f.step(Event::CONTINUOUS);
        f.volumes.saveLearnedDose();
        require(!f.extracting && f.state.programmingTarget == ProgrammingTarget::NONE &&
                    f.volumes.getFlowMeterSetting(doses[0]) == 2,
                "manual stop saves the learned dose after stalled flow");
    }
}
} // namespace

void prolongedGroupExtractions()
{
    for (int number : {1, 2})
        prolongedExtractionContracts(number);
}
