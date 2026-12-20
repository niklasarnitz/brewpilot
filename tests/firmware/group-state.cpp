#include "StateMachineFixture.h"
#include "Scenarios.h"

namespace
{
constexpr Event doseKeys[] = {Event::LEFT_SINGLE_ESPRESSO, Event::LEFT_DOUBLE_ESPRESSO,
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
                event, volumes, history, state.programmingTarget, number),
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
constexpr scale::Request volumetric{1, 43, 0, 180, 0, 104, 1, 240, 0, 224, 1};
constexpr scale::Request openProgram{2, 50, 1};
constexpr scale::Request cancelProgram{2, 51, 0};
constexpr scale::Request armProgram(uint16_t tenths) { return {2, 52, 2, uint8_t(tenths), uint8_t(tenths >> 8)}; }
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
    auto invalidId = volumetric;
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
    testScaleBytes[0] = 1;
    testScaleBytes[2] = 2;
    VolumetricsHelper legacy(f.preferences);
    legacy.setup();
    require(legacy.scale.status()[3] == 0 && !legacy.scale.enabled() && legacy.scale.status()[6] == 10 &&
                legacy.scale.status()[8] == 105 && legacy.scale.status()[10] == 240 && legacy.scale.status()[12] == 232,
            "the retired program mode loads as volumetric and keeps the saved targets");

    for (bool truncated : {false, true})
    {
        GroupFixture cold;
        cold.volumes.writeFlowMeterSetting(doseKeys[0], 250);
        cold.preferences.writeScale(brew);
        if (truncated) testScaleBytes.resize(4);
        else testScaleBytes[0] = 9;
        cold.volumes.setup();
        auto &scale = cold.volumes.scale;
        require(scale.status()[2] == 2 && scale.setTarget(0, 200, false, cold.preferences) == 2,
                "a target edit cannot implicitly select a mode after a storage error");
        cold.step(doseKeys[0]);
        require(!cold.extracting && !scale.owns(1), "invalid scale settings never start an automatic dose");
        scale.configure(armProgram(181), false, cold.preferences);
        require(scale.status()[2] == 2, "programming cannot bypass a storage fault");
        require(scale.setMode(scale::Mode::Off, false, cold.preferences) == 0, "explicitly select volumetric mode");
        cold.step(doseKeys[0]);
        require(cold.extracting, "restoring the mode enables dosing again");
    }
}

void weightDoses()
{
    GroupFixture f;
    auto &control = f.volumes.scale;
    control.configure(brew, false, f.preferences);
    f.volumes.writeFlowMeterSetting(doseKeys[1], 1);
    f.step(doseKeys[1]);
    require(!f.extracting, "never fall back to pulses without the scale");
    f.step(Event::CONTINUOUS);
    require(!f.extracting, "continuous cannot bypass required scale");
    uint32_t id = 0;
    auto weight = [&](int value) { control.update({scale::Link::Ready, value, millis(), id}); };
    weight(0);
    f.step(doseKeys[1]);
    f.step(Event::CONTINUOUS);
    require(!control.tareRequest() && !f.extracting, "already zero cannot demonstrate an executed tare");
    weight(1250);
    f.step(Event::CONTINUOUS);
    id = control.tareRequest();
    control.update({scale::Link::Ready, 0, millis(), id, -1000, 0});
    f.step();
    require(!control.owns(1) && !f.extracting, "cup removal aborts even during continuous tare");
    weight(1250);
    f.step(doseKeys[1]);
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
        f.save();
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
        f.save();
        require(testStorage.at("T_M") == 200, "save deferred tea duration after the weight shot");
        testStorage.erase("T_M");
    }
    testMillis = UINT32_MAX - 300;
    weight(1250);
    f.step(doseKeys[1]);
    f.step(Event::AUTO_BACKFLUSH);
    require(!f.extracting && control.owns(1) && f.state.groupOneActiveButton == doseKeys[1],
            "backflush cannot replace a scale dose during tare");
    require(!control.begin(2, doseKeys[0]), "one cup cannot serve two groups");
    control.configure(volumetric, false, f.preferences);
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
    f.step(doseKeys[1]);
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
        f.step(doseKeys[1]);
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
    f.step(doseKeys[0]);
    f.step(Event::CONTINUOUS);
    require(!control.tareRequest() && !f.extracting, "stop cancels pending tare");
    f.step(doseKeys[0]);
    testMillis += 3000;
    weight(10);
    f.step();
    require(!control.owns(1) && !f.extracting, "missing zero times out closed");
    weight(1200);
    f.step(doseKeys[2]);
    id = f.tare();
    control.update({scale::Link::Ready, 250, millis(), id, 240, 400});
    f.step();
    require(!f.extracting, "a spike still closes the valve");
    for (int i = 0; i < 3; ++i)
    {
        testMillis += 500;
        weight(250);
    }
    f.step(doseKeys[2]);
    id = f.tare();
    weight(239);
    f.step();
    require(f.extracting, "a spike at cutoff cannot teach a shorter dose");
    f.step(Event::CONTINUOUS);
    for (int failure = 0; failure < 5; ++failure)
    {
        weight(1200);
        f.step(doseKeys[2]);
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
    using scale::Program;
    GroupFixture f(2);
    auto &control = f.volumes.scale;
    const auto session = [&] { return Program(control.status()[5]); };
    const auto command = [&](const scale::Request &request, uint8_t result) {
        control.configure(request, true, f.preferences);
        require(control.status()[2] == result, "program command result");
    };
    f.volumes.writeFlowMeterSetting(doseKeys[0], 4);
    command(armProgram(181), 3);
    require(!control.enabled(), "arming needs an open session");
    command(scale::Request{2, 53, 3}, 3);
    command(openProgram, 0);
    control.configure(armProgram(181), true, f.preferences, true);
    require(control.status()[2] == 1, "a keypad programming owner prevents arming by weight");
    require(control.enabled() && session() == Program::Open && !control.required(doseKeys[0], 2),
            "opening connects the scale, even on a busy machine, without claiming the dose keys");
    for (uint16_t invalid : {9, 1001})
    {
        command(armProgram(invalid), 3);
        require(session() == Program::Open, "reject targets outside 1 to 100 g");
    }
    command(armProgram(170), 0);
    command(armProgram(181), 0);
    require(session() == Program::Armed && control.required(doseKeys[0], 2) && !control.required(Event::CONTINUOUS, 2) &&
                !testStorage.count("SCALE"),
            "the latest armed target applies to dose keys only and is never saved");
    control.update({scale::Link::Ready, 50, millis()});
    f.step(doseKeys[0]);
    require(session() == Program::Running, "the dose key starts the program shot");
    command(openProgram, 1);
    f.volumes.queueLearnedTea(300);
    f.save();
    f.actor.loop();
    require(!testStorage.count("T_M") && !control.permitsWater(2), "group two tare defers tea writes and water");
    const auto tare = f.tare();
    require(control.permitsWater(2), "fresh tare permits group two to start");
    control.update({scale::Link::Ready, 0, millis(), tare - 1});
    require(!control.permitsWater(2), "a sample from the previous tare must revoke permission");
    f.step();
    require(!f.extracting && session() == Program::Failed && !control.enabled(),
            "an aborted program shot ends the session unsaved and releases the scale");
    f.save();
    require(testStorage.at("T_M") == 300, "release the deferred write when group two stops");
    for (int pulses : {0, 2, 3, 6, 10, 9})
    {
        command(openProgram, 0);
        command(armProgram(181), 0);
        control.update({scale::Link::Ready, 50, millis()});
        f.step(doseKeys[0]);
        f.flow(3);
        const auto id = f.tare();
        f.flow(pulses);
        f.step();
        require(f.extracting, "ignore old dose while learning");
        if (pulses == 2)
            control.update({scale::Link::Ready, 20, millis(), id, 20, 400});
        else if (pulses == 3)
            control.update({scale::Link::Ready, 20, millis(), id, 20, 181});
        else if (pulses == 10)
            command(cancelProgram, 0);
        else
            control.update({scale::Link::Ready, 181, millis(), id});
        f.step(pulses == 6 ? Event::CONTINUOUS : Event::NONE);
        require(!f.extracting && f.volumes.getFlowMeterSetting(doseKeys[0]) == 4,
                "stop before committing the new pulse count");
        if (pulses == 0)
        {
            command(cancelProgram, 1);
            require(session() == Program::Saving, "canceling cannot discard a reached target");
        }
        if (session() == Program::Saving)
        {
            testMillis += 1500;
            control.update({scale::Link::Ready, 181, millis(), id});
            f.step();
        }
        f.save();
        require(f.volumes.getFlowMeterSetting(doseKeys[0]) == (pulses == 9 ? 9u : 4u) &&
                    session() == (pulses == 9 ? Program::Saved : Program::Failed),
                "save only a nonzero shot that reached the target; STOP, spikes and cancel do not");
        if (pulses == 0)
        {
            f.step(Event::AUTO_BACKFLUSH);
            require(f.extracting && f.state.groupTwoActiveButton == Event::AUTO_BACKFLUSH,
                    "a failed shot with no result to save does not block backflush");
            f.step(Event::CONTINUOUS);
        }
    }
    control.update({scale::Link::Scanning, 0, millis()});
    f.step(doseKeys[0]);
    f.flow(8);
    f.step();
    require(f.extracting, "regular doseKeys work without the scale after programming");
    f.flow(1);
    f.step();
    require(!f.extracting, "learned pulse count stops regular dose");

    for (int end : {384, -100, 411, 368})
    {
        command(openProgram, 0);
        command(armProgram(360), 0);
        control.update({scale::Link::Ready, 500, millis()});
        f.step(doseKeys[0]);
        const auto id = f.tare();
        auto report = [&](int weight, unsigned pulses, unsigned ms) {
            testMillis += ms;
            f.flow(pulses);
            control.update({scale::Link::Ready, weight, millis(), id});
            f.step();
            f.save();
        };
        if (end == 384)
        {
            report(330, 390, 100);
            report(350, 15, 100);
        }
        report(359, 10, 100);
        require(f.extracting, "a previous shot never advances the program cutoff");
        report(362, 5, 100);
        require(!f.extracting && !control.permitsWater(2) && session() == Program::Saving,
                "shut off immediately and keep weighing without saving the raw count");
        report(end, 7, 600);
        if (session() == Program::Saving)
        {
            report(end, 0, 899);
            require(session() == Program::Saving, "wait at least 1.5 seconds after closure");
            report(end, 0, 1);
        }
        // 36.2 - (38.4 - 36.0) = 33.8 g, 40% from 390 to 405 pulses.
        require(session() == (end == 384 ? Program::Saved : Program::Failed) &&
                    f.volumes.getFlowMeterSetting(doseKeys[0]) == 396,
                "interpolate this shot only; reject cup removal, excessive drip and missing history");
    }

    const auto settle = [&](uint32_t &id) {
        command(openProgram, 0);
        command(armProgram(360), 0);
        control.update({scale::Link::Ready, 500, millis()});
        f.step(doseKeys[0]);
        id = f.tare();
    };
    const auto report = [&](uint32_t id, int weight, unsigned pulses, unsigned ms = 100) {
        testMillis += ms;
        f.flow(pulses);
        control.update({scale::Link::Ready, weight, millis(), id});
        f.step();
    };
    for (int failure = 0; failure < 3; ++failure)
    {
        uint32_t id = 0;
        settle(id);
        report(id, 359, 10);
        report(id, 362, 5);
        testMillis += failure == 2 ? 5000 : 600;
        if (failure == 0)
            control.update({scale::Link::Scanning, 0, millis()});
        else
            control.update({scale::Link::Ready, 364, millis(), failure == 1 ? id + 1 : id});
        f.step();
        f.save();
        require(session() == Program::Failed && f.volumes.getFlowMeterSetting(doseKeys[0]) == 396,
                "a lost scale, a new tare or 5 s without a plateau discard the program shot");
    }
    for (bool failWrite : {true, false})
    {
        uint32_t id = 0;
        settle(id);
        report(id, 1, 0);
        // More rising tenths than the history holds; equal readings add no point.
        for (int weight = 100; weight < 160; ++weight)
            report(id, weight, 1);
        report(id, 159, 0);
        report(id, 330, 390);
        report(id, 350, 15);
        report(id, 359, 10);
        report(id, 362, 5);
        f.volumes.queueLearnedDose(doseKeys[1], 5);
        f.save();
        require(session() == Program::Saving, "another dose's save cannot finish a settling program shot");
        report(id, 364, 0, 600);
        report(id, 364, 0, 900);
        require(!f.extracting && session() == Program::Saving && !control.begin(1, doseKeys[0]),
                "no weight shot starts before the learned count is written");
        f.step(Event::CONTINUOUS);
        f.step(doseKeys[1]);
        f.step(Event::AUTO_BACKFLUSH);
        require(!f.extracting && control.required(doseKeys[1], 2) && !control.required(doseKeys[1], 1),
                "the session's group starts no water before its result is written; other groups may");
        command(openProgram, 1);
        require(session() == Program::Saving, "a released program shot keeps its result until it is written");
        testFailWrite = failWrite;
        f.save();
        testFailWrite = false;
        // 36.2 - (36.4 - 36.0) = 35.8 g, 8/9 of the way from 465 to 475 pulses.
        require(session() == (failWrite ? Program::Failed : Program::Saved) &&
                    f.volumes.getFlowMeterSetting(doseKeys[0]) == (failWrite ? 396u : 474u),
                "a failed write ends the session unsaved; a small drip interpolates near the stop");
    }

    command(openProgram, 0);
    command(armProgram(181), 0);
    f.step(Event::CONTINUOUS);
    require(f.extracting && !control.owns(2), "continuous ignores the armed target");
    f.step(Event::CONTINUOUS_HELD);
    require(!f.extracting && f.state.programmingTarget == ProgrammingTarget::NONE && session() == Program::Armed,
            "holding continuous cannot take an armed scale session");
    command(cancelProgram, 0);
    require(session() == Program::Idle && !control.enabled(), "canceling an armed session releases the scale");
    command(cancelProgram, 0);
    require(session() == Program::Idle, "canceling twice is harmless");
    for (bool armed : {false, true})
    {
        command(openProgram, 0);
        if (armed) command(armProgram(181), 0);
        testMillis += scale::sessionTimeoutMs - 1;
        control.update({scale::Link::Scanning, 0, millis()});
        require(session() == (armed ? Program::Armed : Program::Open), "the session lasts two minutes");
        testMillis += 1;
        control.update({scale::Link::Scanning, 0, millis()});
        require(session() == Program::Failed && !control.enabled(), "an unused session times out");
    }

    f.select();
    f.step(Event::CONTINUOUS);
    require(f.state.programmingTarget == ProgrammingTarget::NONE, "keypad programming works again after expiry");

    // In Brew by weight, a continuous shot is weighed but never becomes the program shot.
    control.configure(brew, false, f.preferences);
    command(openProgram, 0);
    command(armProgram(181), 0);
    control.update({scale::Link::Ready, 50, millis()});
    f.step(Event::CONTINUOUS);
    f.tare();
    f.step(Event::CONTINUOUS);
    require(!f.extracting && session() == Program::Armed, "a continuous shot leaves the armed program to a dose key");
    control.update({scale::Link::Ready, 50, millis()});
    f.step(doseKeys[0]);
    const auto id = f.tare();
    f.flow(7);
    control.update({scale::Link::Ready, 181, millis(), id});
    f.step();
    testMillis += 1500;
    control.update({scale::Link::Ready, 181, millis(), id});
    f.step();
    f.save();
    require(session() == Program::Saved && f.volumes.getFlowMeterSetting(doseKeys[0]) == 7,
            "the next dose key runs the armed program");
}

// Two groups: a program result waits for flash while group two pours, and group one starts nothing until then.
void programResultBlocksItsGroup()
{
    using scale::Program;
    StateMachineFixture m;
    auto &control = m.volumes.scale;
    const auto session = [&] { return Program(control.status()[5]); };
    m.volumes.writeFlowMeterSetting(doseKeys[0], 4);
    m.volumes.writeFlowMeterSetting(doseKeys[1], 3);
    control.configure(openProgram, false, m.preferences);
    control.configure(armProgram(181), false, m.preferences);
    m.tick(Event::NONE, Event::CONTINUOUS);
    require(m.state.groupTwoIsExtracting, "group two pours continuously");

    control.update({scale::Link::Ready, 50, millis()});
    m.tick(doseKeys[0]);
    const auto tare = control.tareRequest();
    const auto weigh = [&](int tenths, unsigned ms, Event one = Event::NONE) {
        testMillis += ms;
        control.update({scale::Link::Ready, tenths, millis(), tare});
        m.tick(one, Event::NONE, false, 0);
    };
    weigh(0, 0);
    weigh(0, 100);
    weigh(1, 50);
    require(m.state.groupOneIsExtracting && session() == Program::Running, "group one pours the program shot");
    m.tick(Event::NONE, Event::CONTINUOUS_HELD);
    require(!m.state.groupTwoIsExtracting && m.state.programmingTarget == ProgrammingTarget::NONE,
            "a hold stops continuous water but cannot claim programming during a weighed shot");
    m.tick(Event::NONE, Event::CONTINUOUS);
    for (int i = 0; i < 5; ++i)
        weigh(100, 1000);
    m.pulses(1, 9);
    weigh(181, 100);
    weigh(181, 0, Event::CONTINUOUS);
    require(session() == Program::Saving && control.owns(1) && m.handler.snapshot().scalePhase == scale::Phase::Settling,
            "STOP cannot discard the closing weight");
    weigh(181, 1500);
    require(!m.state.groupOneIsExtracting && m.state.groupTwoIsExtracting && session() == Program::Saving &&
                m.volumes.getFlowMeterSetting(doseKeys[0]) == 4,
            "the settled result waits for flash while group two pours");

    for (Event key : {doseKeys[0], doseKeys[1], doseKeys[2], doseKeys[3], Event::CONTINUOUS, Event::AUTO_BACKFLUSH})
    {
        weigh(181, 100, key);
        require(!m.state.groupOneIsExtracting && !control.owns(1) && m.state.groupOneActiveButton == Event::NONE &&
                    m.state.groupTwoIsExtracting && session() == Program::Saving,
                "group one ignores dose and backflush commands until its program result is saved");
    }

    m.tick(Event::AUTO_BACKFLUSH, Event::CONTINUOUS);
    require(!m.state.groupOneIsExtracting && !m.state.groupTwoIsExtracting && session() == Program::Saved &&
                m.volumes.getFlowMeterSetting(doseKeys[0]) == 9,
            "a chord on the flash-write pass cannot reopen group one when group two closes");
    m.tick();
    require(!m.state.groupOneIsExtracting, "the ignored chord is not replayed after saving");
    m.tick(doseKeys[1]);
    require(m.state.groupOneIsExtracting, "then group one's dose key works");
    m.pulses(1, 3);
    m.tick(Event::NONE, Event::NONE, false, 5000);
    require(!m.state.groupOneIsExtracting, "and stops at its dose");
    const auto &log = m.history.entries();
    const auto &program = log.records[1], &dose = log.records[3];
    require(shots::newest(log) == 3 && program.group == 1 && program.flags == (shots::ByWeight | shots::Programming) &&
                program.weight == 181 && log.records[2].group == 2 && dose.group == 1 &&
                dose.button == uint8_t(doseKeys[1]) && dose.flags == 0 && dose.pulses == 3,
            "both shots on group one are recorded, the program shot with its settled weight");
    m.tick(Event::AUTO_BACKFLUSH);
    require(m.state.groupOneIsExtracting && m.state.groupOneActiveButton == Event::AUTO_BACKFLUSH,
            "a fresh chord works after the programmed result is saved");
}

void doseContracts()
{
    for (int number : {1, 2})
        for (Event dose : doseKeys)
        {
            GroupFixture f(number);
            f.step();
            f.step(Event::CONTINUOUS_HELD);
            f.step(dose);
            require(!f.extracting, "unset doseKeys and idle held events must not start water");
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
        require(f.volumes.writeFlowMeterSetting(doseKeys[0], 3), "seed other-owner dose");
        f.step(doseKeys[0]);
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
        for (Event dose : doseKeys)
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
            f.save(); // The loop saves after the valve has closed.
            require(!f.extracting && f.state.programmingTarget == ProgrammingTarget::NONE,
                    "save ends learning and releases ownership");
            require(f.volumes.getFlowMeterSetting(dose) == 11,
                    "learning saves only pulses since the selected dose began");
            PreferenceHelper rebootPreferences;
            VolumetricsHelper reboot{rebootPreferences};
            reboot.setup();
            require(reboot.getFlowMeterSetting(dose) == 11, "learned dose survives reload");
            for (Event untouched : doseKeys)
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

            for (int failure : {0, 1, 2})
            {
                f.select();
                f.step(dose);
                if (failure != 0)
                    f.flow(19);
                testFailOpen = failure == 1;
                testFailWrite = failure == 2;
                f.step(Event::CONTINUOUS);
                f.step(Event::CONTINUOUS);
                f.step(Event::CONTINUOUS_HELD);
                require(!f.extracting && f.state.programmingTarget == ProgrammingTarget::NONE,
                        "a pending keypad result reserves programming until persistence");
                f.save();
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

    require(f.volumes.writeFlowMeterSetting(doseKeys[0], 2), "seed a two-pulse dose");
    f.step(doseKeys[0]);
    f.flow(1);
    f.step(Event::AUTO_BACKFLUSH);
    require(f.extracting && f.state.groupOneActiveButton == doseKeys[0],
            "a backflush chord below target leaves the active dose unchanged");
    f.flow(1);
    f.step(Event::AUTO_BACKFLUSH);
    require(!f.extracting && f.state.groupOneActiveButton == Event::NONE,
            "a backflush chord on the target pulse must not prevent the dose from stopping");
    f.step();
    require(!f.extracting, "ignored backflush chords are not replayed once the group is idle");
    f.step(Event::AUTO_BACKFLUSH);
    require(f.extracting && f.state.groupOneActiveButton == Event::AUTO_BACKFLUSH,
            "a fresh chord starts backflush when the group is idle");
    f.step(Event::NONE, 10000);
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
        for (Event dose : doseKeys)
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
            f.save(); // The loop saves after the valve has closed.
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
constexpr uint32_t noPulseLimit = 15000;

// Commits the shot the group just submitted and returns the newest record.
shots::Record lastShot(GroupFixture &f)
{
    f.save();
    const auto &log = f.history.entries();
    return log.records[shots::newest(log) % shots::capacity];
}

void noPulseContracts(int number)
{
    require(machineConfig.hasFlowMeters && machineConfig.noPulseLimitMs == noPulseLimit,
            "machines with flow meters stop a shot after 15 s without a pulse");
    const auto idle = [](GroupFixture &f) { return f.group.snapshot().button == uint8_t(Event::NONE); };
    for (uint32_t start : {1u, 0xfffff000u})
    {
        GroupFixture f(number);
        testMillis = start;

        // A dose that never sees a pulse: dead flow meter.
        require(f.volumes.writeFlowMeterSetting(doseKeys[0], 100), "seed a dose");
        f.step(doseKeys[0]);
        f.step(Event::NONE, noPulseLimit - 1);
        require(f.extracting, "a dose without any pulse still runs at 14999 ms");
        f.step(Event::NONE, 1);
        require(!f.extracting && idle(f), "a dose without any pulse stops at 15000 ms");
        auto shot = lastShot(f);
        require(shot.outcome == uint8_t(shots::Outcome::Aborted) && shot.durationTenths == 150 && shot.pulses == 0 &&
                    shot.targetPulses == 100 && shot.flags == 0 && shot.button == 0,
                "the shot record says aborted");
        require(f.volumes.getFlowMeterSetting(doseKeys[0]) == 100, "a stopped dose keeps its setting");

        // Each pulse restarts the 15 s, even a pulse that arrives exactly at the limit.
        f.step(doseKeys[0]);
        f.flow(1);
        f.step(Event::NONE, 10000);
        f.step(Event::NONE, noPulseLimit - 1);
        require(f.extracting, "14999 ms after the last pulse the dose still runs");
        f.flow(1);
        f.step(Event::NONE, 1);
        require(f.extracting, "a pulse at 15000 ms after the last one keeps the dose running");
        f.step(Event::NONE, noPulseLimit - 1);
        require(f.extracting, "the limit counts from the newest pulse");
        f.step(Event::NONE, 1);
        require(!f.extracting && idle(f), "no pulse for 15000 ms stops a dose that had flow");
        shot = lastShot(f);
        require(shot.outcome == uint8_t(shots::Outcome::Aborted) && shot.durationTenths == 400 && shot.pulses == 2,
                "a stalled dose records its pulses and duration");

        // Continuous has no limit, with or without flow.
        f.step(Event::CONTINUOUS);
        f.step(Event::NONE, 240000);
        require(f.extracting, "a continuous shot without any pulse is never cut off");
        f.flow(1);
        f.step(Event::NONE, 240000);
        require(f.extracting, "a continuous shot with stalled flow is never cut off");
        f.step(Event::CONTINUOUS);
        require(!f.extracting, "STOP ends the continuous shot");
        shot = lastShot(f);
        require(shot.outcome == uint8_t(shots::Outcome::Stopped) && shot.button == uint8_t(Event::CONTINUOUS),
                "STOP is recorded as stopped, not aborted");

        // A learning shot stops the same way and saves nothing.
        f.select();
        f.step(doseKeys[1]);
        f.flow(2);
        f.step();
        f.step(Event::NONE, noPulseLimit - 1);
        require(f.extracting && f.state.programmingTarget == f.own, "learning runs at 14999 ms without a pulse");
        f.step(Event::NONE, 1);
        require(!f.extracting && f.state.programmingTarget == ProgrammingTarget::NONE && idle(f),
                "learning stops at 15000 ms without a pulse and releases programming");
        const auto before = testStorage;
        shot = lastShot(f);
        require(testStorage != before, "the aborted shot itself is still recorded in flash");
        require(shot.outcome == uint8_t(shots::Outcome::Aborted) && shot.flags == shots::Programming && shot.pulses == 2,
                "the learning shot is recorded as an aborted programming shot");
        require(f.volumes.getFlowMeterSetting(doseKeys[1]) == 0 && !testStorage.count("FM_P_L_D") &&
                    f.volumes.doseStatus()[1] == 0,
                "an aborted learning shot saves no dose");

        // Flow that keeps arriving is never cut off, however long the shot runs.
        for (bool learning : {false, true})
        {
            require(f.volumes.writeFlowMeterSetting(doseKeys[0], 7), "seed safety dose");
            if (learning)
            {
                f.select();
                f.step(doseKeys[0]);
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
            require(f.extracting, "steady flow has no cutoff at 120000 milliseconds");
            f.step(Event::CONTINUOUS);
            f.save();
            require(!f.extracting && f.state.programmingTarget == ProgrammingTarget::NONE,
                    "manual stop ends prolonged extraction");
            require(f.volumes.getFlowMeterSetting(doseKeys[0]) == (learning ? 120 : 7),
                    "only learning saves the pulse count after prolonged extraction");
        }

        // Stalled flow below the limit leaves learning alone; STOP still saves.
        f.select();
        f.step(doseKeys[0]);
        f.flow(2);
        f.step();
        f.step(Event::NONE, 10001);
        require(f.extracting && f.state.programmingTarget == f.own, "10 s without a pulse does not stop learning");
        f.step(Event::CONTINUOUS);
        f.save();
        require(!f.extracting && f.state.programmingTarget == ProgrammingTarget::NONE &&
                    f.volumes.getFlowMeterSetting(doseKeys[0]) == 2,
                "manual stop saves the learned dose after stalled flow");

        // A weight dose stops at its weight, never for missing pulses.
        auto &control = f.volumes.scale;
        control.configure(brew, false, f.preferences);
        control.update({scale::Link::Ready, 50, millis()});
        f.step(doseKeys[3]);
        const auto tare = f.tare();
        for (uint32_t elapsed = 0; elapsed <= noPulseLimit + 5000; elapsed += 500)
        {
            testMillis += 500;
            control.update({scale::Link::Ready, 100, millis(), tare});
            f.step();
        }
        require(f.extracting && control.owns(number), "a weight dose below its target runs on without pulses");
        f.step(Event::CONTINUOUS);
        control.configure(volumetric, false, f.preferences);
    }
}
} // namespace

void prolongedGroupExtractions()
{
    for (int number : {1, 2})
        noPulseContracts(number);
}

namespace
{
void calibrationOf(int number)
{
    using doses::Calibration;
    GroupFixture f(number);
    const int other = 3 - number;
    const std::string perLitreKey = "FM_PPL_" + std::to_string(number);
    auto &control = f.volumes.scale;
    auto &v = f.volumes;
    const auto state = [&] { return Calibration(v.doseStatus()[3]); };
    const auto perLitre = [&] { return v.doseStatus()[13 + 2 * (number - 1)] | (v.doseStatus()[14 + 2 * (number - 1)] << 8); };
    uint8_t id = 0;
    const auto send = [&](uint8_t command) {
        v.configureDoses({2, ++id, command, uint8_t(number)}, false);
        return v.doseStatus()[2];
    };
    require(send(0) == 0 && state() == Calibration::Idle, "canceling without a session is harmless");
    require(!control.enabled() && !control.required(Event::CONTINUOUS, number), "volumetric mode leaves the scale off");
    require(send(1) == 0 && state() == Calibration::Armed && v.doseStatus()[4] == number && control.enabled() &&
                control.required(Event::CONTINUOUS, number) && !control.required(doseKeys[0], number) &&
                !control.required(Event::CONTINUOUS, other),
            "arming connects the scale and claims only this group's Continuous key");
    control.configure(openProgram, false, f.preferences);
    require(control.status()[2] == 1, "a program-by-weight session waits for calibration");
    control.configure(armProgram(181), false, f.preferences);
    require(control.status()[2] == 3 && state() == Calibration::Armed && v.doseStatus()[4] == number,
            "a program target cannot arm the calibration session");
    testMillis += scale::sessionTimeoutMs - 1;
    control.update({scale::Link::Scanning, 0, millis()});
    require(state() == Calibration::Armed, "an armed calibration lasts two minutes");
    testMillis += 1;
    control.update({scale::Link::Scanning, 0, millis()});
    require(state() == Calibration::Failed && !control.enabled(), "an unused calibration times out");
    control.configure(openProgram, false, f.preferences);
    require(send(1) == 1, "calibration waits for a program-by-weight session");
    testMillis += scale::sessionTimeoutMs;
    control.update({scale::Link::Scanning, 0, millis()});
    require(send(1) == 0, "an ended program session no longer blocks calibration");
    control.update({scale::Link::Ready, 50, millis()});
    require(control.begin(other, Event::CONTINUOUS) && !control.calibrating(), "only the armed group calibrates");
    control.release(other);
    require(state() == Calibration::Armed, "another group's shot keeps the calibration armed");
    // In brew-by-weight mode a dose key also needs the scale, but it is a dose, not the calibration shot.
    control.configure(brew, false, f.preferences);
    control.update({scale::Link::Ready, 50, millis()});
    require(control.begin(number, doseKeys[0]) && !control.calibrating() && state() == Calibration::Armed,
            "a dose key on the armed group does not start the calibration shot");
    control.release(number);
    control.configure(volumetric, false, f.preferences);
    require(state() == Calibration::Armed, "the dose shot leaves the calibration armed");
    require(send(0) == 0 && state() == Calibration::Idle, "cancel disarms");

    uint32_t tare = 0;
    const auto weigh = [&](int tenths, unsigned ms = 100, Event event = Event::NONE) {
        testMillis += ms;
        control.update({scale::Link::Ready, tenths, millis(), tare});
        f.step(event);
    };
    const auto start = [&] {
        send(1);
        control.update({scale::Link::Ready, 50, millis()});
        f.step(Event::CONTINUOUS);
        require(state() == Calibration::Running && !f.extracting, "Continuous on the armed group starts taring");
        tare = f.tare();
    };
    start();
    require(send(1) == 1, "a running calibration cannot be armed again");
    f.flow(399);
    weigh(1999);
    require(f.extracting, "keep filling the bowl below 200 g");
    f.flow(1);
    weigh(2003);
    require(!f.extracting && state() == Calibration::Settling, "close at 200 g and wait for the drip");
    require(send(0) == 1 && state() == Calibration::Settling, "cancel cannot discard a full bowl");
    weigh(2010, 600, Event::CONTINUOUS);
    weigh(2010, 899);
    require(state() == Calibration::Settling && control.owns(number), "wait 1.5 s after closing");
    weigh(2010, 1);
    require(!control.owns(number) && state() == Calibration::Settling, "a stable weight ends the shot");
    f.save();
    // 400 pulses for 201.0 g: 1990.05 pulses per litre.
    require(state() == Calibration::Saved && perLitre() == 1990 &&
                testStorage.at(perLitreKey) == 1990 && !shots::newest(f.history.entries()),
            "save pulses per litre, rounded, without recording a shot");

    for (int failure = 0; failure < 5; ++failure)
    {
        start();
        if (failure == 0)
            weigh(500, 100, Event::CONTINUOUS);
        else if (failure == 1)
        {
            send(0);
            weigh(500);
        }
        else
        {
            // 13200 pulses for 200 g would be 66000 pulses per litre.
            f.flow(failure == 3 ? 13200 : 400);
            weigh(2000);
            weigh(failure == 2 ? 500 : 2000, 1500);
            weigh(2000, 500);
        }
        testFailWrite = failure == 4;
        f.save();
        testFailWrite = false;
        require(!f.extracting && !control.owns(number) && state() == Calibration::Failed &&
                    testStorage.at(perLitreKey) == 1990 && perLitre() == 1990,
                "STOP, cancel, a removed bowl, an impossible count and a failed write keep the old calibration");
    }
}
} // namespace

void calibration()
{
    for (int number : activeGroups)
        calibrationOf(number);
}

void weightShotRecords()
{
    StateMachineFixture m;
    auto &control = m.volumes.scale;
    control.configure(brew, false, m.preferences);
    uint32_t tare = 0;
    const auto weigh = [&](int tenths, unsigned ms) {
        testMillis += ms;
        control.update({scale::Link::Ready, tenths, millis(), tare});
        m.tick(Event::NONE, Event::NONE, false, 0);
    };
    const auto start = [&] {
        control.update({scale::Link::Ready, 1200, millis(), tare});
        m.tick(doseKeys[2]);
        const auto activity = telemetry::encodeScale(m.handler.snapshot(), control.status());
        require(activity[18] == 1 && activity[19] == 1, "report group one taring before water flows");
        tare = control.tareRequest();
        weigh(0, 0);
        weigh(0, 100);
        weigh(1, 50);
        require(m.state.groupOneIsExtracting, "the weight shot runs after the tare");
        for (int i = 0; i < 6; ++i)
            weigh(100, 1000);
    };
    const auto newest = [&] { return shots::newest(m.history.entries()); };
    const auto last = [&] { return m.history.entries().records[newest() % shots::capacity]; };

    start();
    weigh(241, 100);
    require(!m.state.groupOneIsExtracting && !newest(), "a reached shot waits for its drip before it is recorded");
    weigh(250, 600);
    weigh(250, 900);
    auto shot = last();
    require(newest() == 1 && shot.button == 2 && shot.outcome == 0 && shot.flags == shots::ByWeight && shot.durationTenths == 61 &&
                shot.weight == 250 && shot.targetTenths == 240 && shot.correction == 0,
            "record the settled weight and the 24 g target");

    // Half of the 1 g overshoot closes the next shot 0.5 g early.
    start();
    weigh(236, 100);
    weigh(-1000, 600);
    shot = last();
    require(newest() == 2 && shot.weight == 236 && shot.correction == 5 && shot.targetTenths == 240,
            "without a plateau, record the weight at the stop and the correction used");

    start();
    m.tick(Event::NONE, Event::NONE, false, 1000);
    shot = last();
    require(newest() == 3 && shot.outcome == 2 && shot.weight == shots::unknownWeight && shot.durationTenths == 70,
            "a stale scale aborts the shot and leaves its weight unknown");

    // A weight dose that fails its tare pours nothing and records nothing; the next shot starts clean.
    control.update({scale::Link::Ready, 1200, millis(), tare});
    m.tick(doseKeys[2]);
    m.tick(Event::NONE, Event::NONE, false, 3000);
    require(!control.owns(1) && !m.state.groupOneIsExtracting && newest() == 3, "a failed tare is not a shot");
    control.configure(volumetric, false, m.preferences);
    m.tick(Event::CONTINUOUS);
    m.tick(Event::CONTINUOUS, Event::NONE, false, 5000);
    shot = last();
    require(newest() == 4 && shot.button == uint8_t(Event::CONTINUOUS) && shot.outcome == uint8_t(shots::Outcome::Stopped),
            "a shot stopped by hand after a failed tare is recorded as stopped, not aborted");
}

// Two groups: a weight session on group two does not mark or hide group one's volumetric shots.
void weightSessionsAreGroupScoped()
{
    StateMachineFixture m;
    auto &control = m.volumes.scale;
    auto &v = m.volumes;
    v.writeFlowMeterSetting(doseKeys[0], 7);
    uint32_t tare = 0;
    const auto weigh = [&](int tenths, unsigned ms, Event one = Event::NONE) {
        testMillis += ms;
        control.update({scale::Link::Ready, tenths, millis(), tare});
        m.tick(one, Event::NONE, false, 0);
    };
    // Starts the armed weight shot on group two, then a 6.1 s dose of seven pulses on group one.
    const auto pourBoth = [&](Event two) {
        control.update({scale::Link::Ready, 50, millis()});
        m.tick(Event::NONE, two);
        tare = control.tareRequest();
        weigh(0, 0);
        weigh(0, 100);
        weigh(1, 50);
        require(m.state.groupTwoIsExtracting && control.owns(2), "group two pours by weight");
        weigh(20, 100, doseKeys[0]);
        const auto activity = telemetry::encodeScale(m.handler.snapshot(), control.status());
        require(activity[18] == 2 && activity[19] == 2, "only group two owns the weight during concurrent pours");
        for (int i = 0; i < 6; ++i)
            weigh(20, 1000);
        m.pulses(1, 7);
        weigh(20, 100);
        require(!m.state.groupOneIsExtracting && m.state.groupTwoIsExtracting, "group one reaches its dose first");
        const auto &log = m.history.entries();
        return log.records[shots::newest(log) % shots::capacity];
    };

    control.configure(openProgram, false, m.preferences);
    control.configure(armProgram(181), false, m.preferences);
    auto shot = pourBoth(doseKeys[1]);
    require(control.status()[5] == uint8_t(scale::Program::Running) && shot.seq == 1 && shot.group == 1 &&
                shot.flags == 0 && shot.targetPulses == 7 && shot.outcome == uint8_t(shots::Outcome::Target),
            "a program shot on group two leaves group one's dose an ordinary shot with its target");
    m.tick(Event::NONE, Event::CONTINUOUS);

    v.configureDoses({2, 1, 1, 2}, false);
    require(v.doseStatus()[2] == 0, "arm the calibration of group two");
    shot = pourBoth(Event::CONTINUOUS);
    require(control.calibrating() && shot.group == 1 && shot.flags == 0 && shot.targetPulses == 7 && shot.seq == 3,
            "a calibration shot on group two does not keep group one's dose out of the history");
}
