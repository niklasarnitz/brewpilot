#include "StateMachineFixture.h"
#include "Scenarios.h"
#include "RelayInterlock.h"
#include <esp_timer.h>
#include "storage/Diagnostics.h"

namespace
{
using diagnostics::Code;
using diagnostics::ScaleAbort;
using diagnostics::journal;

void expectDiagnostic(Code code, int group, int32_t measurement)
{
    const auto &log = journal.entries();
    require(log.size == 1 && log.events[0].code == code && log.events[0].context == group &&
                log.events[0].measurement == measurement && log.events[0].severity == diagnostics::Severity::Error,
            "expected exactly one error with the source's group and cause");
}

constexpr Event doseKeys[] = {Event::LEFT_SINGLE_ESPRESSO, Event::LEFT_DOUBLE_ESPRESSO,
                           Event::RIGHT_SINGLE_ESPRESSO, Event::RIGHT_DOUBLE_ESPRESSO};

// Reuse the real persistence and state fixture, but invoke only the public
// group handler API so boiler/tea scheduling cannot hide a group transition.
struct GroupFixture : StateMachineFixture
{
    const GroupState &observed;
    Event event = Event::NONE;
    GroupHeadStateHandler group;
    ProgrammingTarget own;
    bool valveOpen = false;

    explicit GroupFixture(int number = 1)
        : observed(number == 1 ? state.groupOne : state.groupTwo),
          group(number == 1 ? state.groupOne : state.groupTwo, event, volumes, history, handler.usageCounters(), number),
          own(number == 1 ? ProgrammingTarget::GROUP_ONE : ProgrammingTarget::GROUP_TWO) {}

    void step(Event next = Event::NONE, uint32_t elapsed = 0)
    {
        testMillis += elapsed;
        event = next;
        group.handleState(group.sample(), millis());
        applyValve();
    }

    void applyValve()
    {
        std::optional<FlowMeter::Sample> wet, closed;
        if (observed.open()) wet = group.meter.sample();
        else if (valveOpen) closed = group.meter.sample();
        valveOpen = observed.open();
        group.outputsApplied(wet, closed, group.outputWeight(), false);
    }

    void flow(unsigned count)
    {
        while (count--)
            group.meter.pulse();
    }

    uint32_t tare()
    {
        auto &control = volumes.scale;
        const auto id = control.tareRequest();
        require(id && !observed.open(), "valve stays closed pending hardware tare");
        require(state.backflushSettingBusy(), "a reserved group blocks settings while taring");
        control.update({scale::Link::Ready, 0, millis(), id});
        step();
        step(Event::NONE, 100);
        require(!observed.open(), "polling one zero twice is not stable zero");
        control.update({scale::Link::Ready, 1, millis(), id});
        step();
        require(observed.open() && !control.tareRequest(), "two fresh near-zero reports release water");
        return id;
    }

    void select()
    {
        step(Event::CONTINUOUS);
        require(observed.open(), "continuous starts extraction before selection");
        step(Event::CONTINUOUS_HELD, 2000);
        require(!observed.open() && state.programming.keypad() == own,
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
    require(f.volumes.scaleStatus()[4] == 0, "flow meter builds default to scale off");
    for (auto index : {0, 2, 3, 10})
    {
        auto invalid = brew;
        invalid[index] = index == 3 ? 9 : 255;
        f.volumes.configureScale(invalid, false);
        require(f.volumes.scaleStatus()[2] == 3, "reject invalid version, mode and targets");
    }
    f.volumes.configureScale(brew, true);
    require(f.volumes.scaleStatus()[2] == 1 && testStorage.empty(), "busy machine rejects settings");
    f.volumes.configureScale(brew, false);
    require(f.volumes.scaleStatus()[2] == 3 && !f.volumes.scaleEnabled() && !testBlobs.count("DOSE_CFG"),
            "legacy settings packet cannot confirm a destructive mode change");
    require(f.volumes.dose.setMode(DoseMode::BrewByWeight, true, false) == 0, "confirm the mode separately");
    for (bool failOpen : {true, false})
    {
        testFailOpen = failOpen;
        testFailWrite = !failOpen;
        f.volumes.configureScale(brew, false);
        require(f.volumes.scaleStatus()[2] == 2 && f.volumes.dose.settings().targets == DoseValues{}, "failed save must not apply");
    }
    testFailOpen = testFailWrite = false;
    f.volumes.configureScale(brew, false);
    control.update({scale::Link::Ready, -2, millis()});
    require(f.volumes.scaleStatus() == scale::Status{2,42,0,1,3,0,10,0,105,1,240,0,232,3,254,255,255,255},
            "BLE reports applied targets and signed tenths in little endian");
    const auto saved = f.volumes.scaleStatus();
    auto invalidId = volumetric;
    invalidId[1] = 0;
    f.volumes.configureScale(invalidId, false);
    require(f.volumes.scaleStatus() == saved, "a reserved zero cannot corrupt the previous acknowledgement");
    VolumetricsHelper reboot(f.preferences);
    reboot.setup();
    require(reboot.scaleStatus()[3] == 1 && reboot.scaleStatus()[8] == 105, "load mode and targets together");
    for (bool truncated : {false, true})
    {
        GroupFixture cold;
        require(cold.preferences.writeDoseSettings({DoseMode::BrewByWeight, {181, 0, 0, 0}}) == PreferenceHelper::DoseWrite::Saved,
                "seed a current record before simulating corruption");
        if (truncated) testBlobs.at("DOSE_CFG").resize(4);
        else testBlobs.at("DOSE_CFG")[0] = 9;
        cold.volumes.setup();
        auto &scale = cold.volumes.scale;
        require(cold.volumes.scaleStatus()[2] == 2 && cold.volumes.dose.setWeightTarget(0, 200, false) == 2,
                "a target edit cannot implicitly select a mode after a storage error");
        cold.volumes.configureScale(volumetric, false);
        require(cold.volumes.scaleStatus()[2] == 2, "a legacy scale packet cannot repair an unreadable snapshot");
        cold.step(doseKeys[0]);
        require(!cold.observed.open() && !scale.owns(1), "invalid scale settings never start an automatic dose");
        cold.volumes.configureScale(armProgram(181), false);
        require(cold.volumes.scaleStatus()[2] == 2, "programming cannot bypass a storage fault");
        require(cold.volumes.dose.setMode(DoseMode::Volumetric, true, false) == 2, "unknown settings cannot be replaced by a mode selection");
        cold.step(doseKeys[0]);
        require(!cold.observed.open(), "a mode selection cannot bypass the corrupt preset record");
    }
}

void weightDoses()
{
    GroupFixture f;
    auto &control = f.volumes.scale;
    f.enableWeight(brew);
    require(!f.volumes.writeFlowMeterSetting(doseKeys[1], 1), "inactive pulse edits are rejected");
    journal.clear();
    f.step(doseKeys[1]);
    require(!f.observed.open(), "never fall back to pulses without the scale");
    expectDiagnostic(Code::ScaleUnavailable, 1, int32_t(doseKeys[1]));
    f.step(Event::CONTINUOUS);
    require(f.observed.open() && !control.owns(1) && !control.tareRequest(), "manual Continuous opens without a scale in Brew mode");
    f.step(Event::CONTINUOUS_HELD, 91000);
    require(f.observed.open() && !f.state.programming.busy(), "holding Continuous in Brew keeps manual water running");
    f.step(Event::CONTINUOUS);
    require(!f.observed.open(), "a fresh Continuous press stops the manual pour");
    journal.clear();
    scale::Sample resumed{scale::Link::Ready, 50, millis()};
    resumed.interrupted = true;
    control.update(resumed);
    f.step(doseKeys[1]);
    require(!control.activeGroup() && !f.observed.open(), "a gap at the start cannot authorize a tare");
    journal.clear();
    uint32_t id = 0;
    auto weight = [&](int value) { control.update({scale::Link::Ready, value, millis(), id}); };
    weight(-25);
    require(scale::Link(f.volumes.scaleStatus()[4]) == scale::Link::Ready, "a negative weight before a shot is not a lost scale");
    f.step(doseKeys[1]);
    require(control.owns(1) && control.tareRequest() && !f.observed.open(), "a negative weight starts a tare, never water");
    f.step();
    require(control.owns(1) && !f.observed.open(), "readings before the tare cannot abort it");
    control.update({scale::Link::Ready, -(scale::zeroTenths + 1), millis(), control.tareRequest()});
    f.step();
    require(control.owns(1) && !f.observed.open(), "a tared weight just outside the zero tolerance waits");
    f.step(Event::CONTINUOUS);
    require(!control.owns(1) && !f.observed.open(), "STOP ends the tare");
    require(!journal.entries().size, "negative pre-tare offset, tolerance wait and manual STOP are not errors");
    weight(0);
    f.step(doseKeys[1]);
    id = f.tare();
    f.step(Event::CONTINUOUS);
    require(!control.owns(1) && !f.observed.open(), "a pre-tared shot can be stopped normally");
    weight(1250);
    require(!control.begin(0, doseKeys[0], millis(), true) && !control.begin(3, doseKeys[0], millis(), true),
            "only the two physical groups can own the scale");
    auto &channel = control.forGroup(1);
    require(channel.progress(doseKeys[0], 0, millis(), f.volumes.dose) == ScaleControl::Progress::Abort,
            "a ready scale with no owner cannot advance a dose");
    f.step(doseKeys[1]);
    id = control.tareRequest();
    require(channel.progress(Event::NONE, 0, millis(), f.volumes.dose) == ScaleControl::Progress::Abort,
            "an invalid button cannot advance a dose");
    require(channel.progress(Event::CONTINUOUS, 0, millis(), f.volumes.dose) == ScaleControl::Progress::Abort,
            "an unarmed Continuous event cannot advance a weighed shot");
    control.update({scale::Link::Ready, 0, millis(), id, -1000, 0});
    f.step();
    require(!control.owns(1) && !f.observed.open(), "cup removal aborts even during tare");
    expectDiagnostic(Code::ScaleAborted, 1, int32_t(ScaleAbort::CupRemoved));
    journal.clear();
    weight(1250);
    f.step(doseKeys[1]);
    id = control.tareRequest();
    weight(0);
    f.step();
    testMillis += 100;
    weight(0);
    ++scale::Sample::generation;
    f.step();
    require(!control.owns(1) && !f.observed.open(), "disconnect after the second zero prevents water release");
    expectDiagnostic(Code::ScaleAborted, 1, int32_t(ScaleAbort::LinkLost));
    for (int failure : {0, 1})
    {
        journal.clear();
        weight(1250);
        f.step(doseKeys[1]);
        id = f.tare();
        f.volumes.queueLearnedTea(200);
        f.save();
        require(!testStorage.count("T_M"), "do not write tea duration during a weight shot");
        if (failure == 0) ++scale::Sample::generation;
        if (failure == 1) testMillis += 1000;
        f.handler.applyOutputs(f.actor);
        const auto report = f.handler.snapshot();
        require(!(report.flags & 0x0a) && report.one.button == uint8_t(Event::NONE) && !control.owns(1),
                "interlock abort releases the group and reports idle before the next tick");
        require(testPins[4] == machineConfig.relayConfig.groupOneInverted &&
                    testPins[5] == machineConfig.relayConfig.pumpInverted,
                "a disconnect or timeout before actuation keeps valve and pump off");
        expectDiagnostic(Code::ScaleAborted, 1, int32_t(ScaleAbort::WaterInterlock));
        f.save();
        require(testStorage.at("T_M") == 200, "save deferred tea duration after the weight shot");
        testStorage.erase("T_M");
    }
    testMillis = UINT32_MAX - 300;
    weight(1250);
    f.step(doseKeys[1]);
    f.step(Event::AUTO_BACKFLUSH);
    require(!f.observed.open() && control.owns(1) && f.state.groupOne.button() == doseKeys[1],
            "backflush cannot replace a scale dose during tare");
    require(!control.begin(2, doseKeys[0], millis(), true), "one cup cannot serve two groups");
    f.volumes.configureScale(volumetric, false);
    require(f.volumes.scaleStatus()[2] == 1, "cannot change modes during tare");
    weight(0);
    f.step();
    f.step(Event::NONE, 150);
    require(!f.observed.open(), "pre-command zero cannot open valve");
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
    require(!f.observed.open(), "an intermediate 5 g report interrupts zero stability");
    id = f.tare();
    f.flow(10);
    weight(360);
    f.step(Event::NONE, 500);
    require(f.observed.open() && f.volumes.scaleStatus()[14] == 104, "36.0 g net is below 36.1 g across rollover");
    control.update({scale::Link::Ready, 360, millis(), id, 360, 361});
    f.step();
    require(!f.observed.open(), "an intermediate target crossing stops independently of pulses");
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
    weight(340);
    f.step();
    require(f.observed.open(), "do not close before the learned cutoff");
    weight(341);
    f.step();
    require(!f.observed.open(), "close 2 g early after observing 2 g of overshoot");
    weight(-1000);
    for (int delay : {0, 5000})
    {
        weight(1200);
        f.step(doseKeys[1]);
        id = f.tare();
        weight(340);
        f.step();
        require(f.observed.open(), "discard implausible end weights");
        weight(341);
        f.step();
        require(!f.observed.open(), "retain previous correction after invalid reading");
        testMillis += delay;
        weight(delay ? 380 : 402);
        testMillis += 1600;
        weight(380);
    }
    f.step(Event::CONTINUOUS);
    require(f.observed.open() && !control.tareRequest(), "manual Continuous does not tare a connected scale either");
    control.update({scale::Link::Ready, -1000, millis()});
    f.actor.scaleLost();
    f.step();
    require(f.observed.open(), "manual Continuous ignores scale cutoffs");
    f.step(Event::CONTINUOUS);
    weight(1200);
    f.step(doseKeys[0]);
    f.step(Event::CONTINUOUS);
    require(!control.tareRequest() && !f.observed.open(), "stop cancels pending tare");
    journal.clear();
    f.step(doseKeys[0]);
    testMillis += 3000;
    weight(10);
    f.step();
    require(!control.owns(1) && !f.observed.open(), "missing zero times out closed");
    expectDiagnostic(Code::ScaleAborted, 1, int32_t(ScaleAbort::TareTimeout));
    weight(1200);
    f.step(doseKeys[2]);
    id = f.tare();
    control.update({scale::Link::Ready, 250, millis(), id, 240, 400});
    f.step();
    require(!f.observed.open(), "a spike still closes the valve");
    for (int i = 0; i < 3; ++i)
    {
        testMillis += 500;
        weight(250);
    }
    f.step(doseKeys[2]);
    id = f.tare();
    weight(239);
    f.step();
    require(f.observed.open(), "a spike at cutoff cannot teach a shorter dose");
    f.step(Event::CONTINUOUS);
}

void weightProgramming()
{
    using scale::Program;
    constexpr int number = activeGroups.back();
    GroupFixture f(number);
    auto &control = f.volumes.scale;
    const auto session = [&] { return Program(f.volumes.scaleStatus()[5]); };
    const auto command = [&](const scale::Request &request, uint8_t result) {
        f.volumes.configureScale(request, true);
        require(f.volumes.scaleStatus()[2] == result, "program command result");
    };
    f.volumes.writeFlowMeterSetting(doseKeys[0], 4);
    command(armProgram(181), 3);
    require(!f.volumes.scaleEnabled(), "arming needs an open session");
    f.select();
    command(armProgram(181), 1);
    f.step(Event::CONTINUOUS);
    command(scale::Request{2, 53, 3}, 3);
    for (auto bad : {scale::Request{2, 53, 3}, armProgram(9)})
    {
        f.volumes.configureScale(bad, true, true);
        require(f.volumes.scaleStatus()[2] == 3, "invalid packets remain invalid while busy");
    }
    command(openProgram, 0);
    f.volumes.configureScale(armProgram(181), true, true);
    require(f.volumes.scaleStatus()[2] == 1, "a keypad programming owner prevents arming by weight");
    require(f.volumes.scaleEnabled() && session() == Program::Open && !control.required(doseKeys[0], number),
            "opening connects the scale, even on a busy machine, without claiming the dose keys");
    for (uint16_t invalid : {9, 1001})
    {
        command(armProgram(invalid), 3);
        require(session() == Program::Open, "reject targets outside 1 to 100 g");
    }
    command(armProgram(170), 0);
    command(armProgram(181), 0);
    require(session() == Program::Armed && control.required(doseKeys[0], number) && !control.required(Event::CONTINUOUS, number) &&
                !testStorage.count("SCALE"),
            "the latest armed target applies to dose keys only and is never saved");
    control.update({scale::Link::Ready, 50, millis()});
    f.step(doseKeys[0]);
    require(session() == Program::Running, "the dose key starts the program shot");
    command(openProgram, 1);
    command(armProgram(360), 1);
    f.volumes.queueLearnedTea(300);
    f.save();
    f.handler.applyOutputs(f.actor);
    require(!testStorage.count("T_M") && !f.observed.open(), "tare defers tea writes and water");
    const auto tare = f.tare();
    control.update({scale::Link::Ready, 0, millis(), tare - 1});
    f.step();
    require(!f.observed.open() && session() == Program::Failed && !f.volumes.scaleEnabled(),
            "an aborted program shot ends the session unsaved and releases the scale");
    f.save();
    require(!testStorage.count("T_M"), "a competing tea result cannot outlive the program owner");
    for (int pulses : {0, 2, 3, 6, 10, 11, 9})
    {
        journal.clear();
        command(openProgram, 0);
        command(armProgram(181), 0);
        control.update({scale::Link::Ready, 50, millis()});
        f.step(doseKeys[0]);
        f.flow(3);
        const auto id = f.tare();
        f.flow(pulses);
        f.step();
        require(f.observed.open(), "ignore old dose while learning");
        if (pulses == 2)
            control.update({scale::Link::Ready, 20, millis(), id, 20, 400});
        else if (pulses == 3)
            control.update({scale::Link::Ready, 20, millis(), id, 20, 181});
        else if (pulses == 10)
            command(cancelProgram, 0);
        else if (pulses == 11)
        {
            testMillis += 90000;
            control.update({scale::Link::Ready, 20, millis(), id});
        }
        else
            control.update({scale::Link::Ready, 181, millis(), id});
        f.step(pulses == 6 ? Event::CONTINUOUS : Event::NONE);
        require(!f.observed.open() && f.volumes.getFlowMeterSetting(doseKeys[0]) == 4,
                "stop before committing the new pulse count");
        if (pulses == 0)
        {
            command(armProgram(360), 1);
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
            expectDiagnostic(Code::ScaleAborted, number, int32_t(ScaleAbort::NoLearnableFlow));
        else if (pulses == 2 || pulses == 3)
            expectDiagnostic(Code::ScaleAborted, number, int32_t(ScaleAbort::ImplausiblePeak));
        else if (pulses == 11)
            expectDiagnostic(Code::ScaleAborted, number, int32_t(ScaleAbort::PourTimeout));
        else
            require(!journal.entries().size, "manual STOP, app cancel and accepted target do not emit errors");
        if (pulses == 0)
        {
            f.step(Event::AUTO_BACKFLUSH);
            require(f.observed.open() && f.observed.button() == Event::AUTO_BACKFLUSH,
                    "a failed shot with no result to save does not block backflush");
            f.step(Event::CONTINUOUS);
        }
    }
    control.update({scale::Link::Scanning, 0, millis()});
    f.step(doseKeys[0]);
    f.flow(8);
    f.step();
    require(f.observed.open(), "regular doseKeys work without the scale after programming");
    f.flow(1);
    f.step();
    require(!f.observed.open(), "learned pulse count stops regular dose");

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
        require(f.observed.open(), "a previous shot never advances the program cutoff");
        report(362, 5, 100);
        require(!f.observed.open() && session() == Program::Saving,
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
        journal.clear();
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
                "a lost scale, a new tare or a drip beyond the measured history discard the program shot");
        expectDiagnostic(Code::ScaleAborted, number,
                         int32_t(failure == 2 ? ScaleAbort::NoLearnableFlow : ScaleAbort::InvalidSettlement));
    }
    // Drips and scale noise: ±0.2 g still settles, and after 5 s the latest weight stands.
    for (bool noisy : {false, true})
    {
        uint32_t id = 0;
        settle(id);
        report(id, 1, 0);
        report(id, 300, 300);
        report(id, 350, 50);
        report(id, 359, 9);
        report(id, 362, 3);
        require(session() == Program::Saving, "the program shot closes at its target");
        const int high = noisy ? 366 : 364;
        if (noisy)
        {
            // A batch spread wider than the jitter allowance restarts the wait.
            testMillis += 100;
            control.update({scale::Link::Ready, 363, millis(), id, 360, 364});
            f.step();
        }
        for (int i = 0; i < 6 && control.owns(number); ++i)
        {
            report(id, i % 2 ? high : 363, 0, noisy ? 900 : 400);
            require(noisy || i < 3 || !control.owns(number), "a weight within 0.2 g settles");
            require(!noisy || i == 5 || control.owns(number), "a moving weight waits up to 5 s");
        }
        f.save();
        // Settled at 36.4 g: 36.2 - 0.4 = 35.8 g. After 5 s at 36.6 g: 36.2 - 0.6 = 35.6 g.
        require(session() == Program::Saved && f.volumes.getFlowMeterSetting(doseKeys[0]) == (noisy ? 356u : 358u),
                "a jittering or still dripping weight teaches its dose instead of failing");
        f.volumes.writeFlowMeterSetting(doseKeys[0], 396);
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
        require(!f.observed.open() && session() == Program::Saving && !control.begin(1, doseKeys[0], millis(), false),
                "no weight shot starts before the learned count is written");
        f.step(Event::CONTINUOUS);
        f.step(doseKeys[1]);
        f.step(Event::AUTO_BACKFLUSH);
        require(!f.observed.open() && control.required(doseKeys[1], number) && !control.required(doseKeys[1], 3 - number),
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
    require(f.observed.open() && !control.owns(number), "continuous ignores the armed target");
    f.step(Event::CONTINUOUS_HELD);
    require(!f.observed.open() && f.state.programming.keypad() == ProgrammingTarget::NONE && session() == Program::Armed,
            "holding continuous cannot take an armed scale session");
    command(cancelProgram, 0);
    require(session() == Program::Idle && !f.volumes.scaleEnabled(), "canceling an armed session releases the scale");
    control.update({scale::Link::Ready, 50, millis()});
    require(!control.begin(number, doseKeys[0], millis(), false),
            "a left-over ready sample cannot start a scale shot after cancellation");
    command(cancelProgram, 0);
    require(session() == Program::Idle, "canceling twice is harmless");
    journal.clear();
    for (bool armed : {false, true})
    {
        command(openProgram, 0);
        if (armed) command(armProgram(181), 0);
        testMillis += scale::sessionTimeoutMs - 1;
        control.update({scale::Link::Scanning, 0, millis()});
        require(session() == (armed ? Program::Armed : Program::Open), "the session lasts two minutes");
        testMillis += 1;
        control.update({scale::Link::Scanning, 0, millis()});
        require(session() == Program::Failed && !f.volumes.scaleEnabled(), "an unused session times out");
    }
    require(!journal.entries().size, "routine expiry of an open or armed program is not an error");

    f.select();
    f.step(Event::CONTINUOUS);
    require(f.state.programming.keypad() == ProgrammingTarget::NONE, "keypad programming works again after expiry");

    // In Brew by Weight, learning a pulse target would silently create an inactive dose.
    f.enableWeight(brew);
    command(openProgram, 0);
    command(armProgram(181), 3);
    command(cancelProgram, 0);
}

namespace
{
using scale::Program;

struct TimedWeightFixture : GroupFixture
{
    static constexpr int number = activeGroups.back();
    static constexpr auto dose = doseKeys[1];
    static constexpr const char *doseKey = "DOSE_CFG";

    ScaleControl &control = volumes.scale;
    DoseSettings previous;
    std::string persisted;
    uint32_t tareId;

    TimedWeightFixture() : GroupFixture(number)
    {
        journal.clear();
        require(volumes.dose.setMode(DoseMode::Timed, true, false) == 0 &&
                    volumes.dose.setTargets(DoseMode::Timed, {123, 97, 0, 456}) == 0 &&
                    volumes.dose.setName(1, "House", false) == 0,
                "seed a distinct Timed dose and its siblings");
        previous = volumes.dose.settings();
        persisted = testBlobs.at(doseKey);
        testMillis = UINT32_MAX - 8000;
        volumes.configureScale(openProgram, false);
        require(session() == Program::Open, "Timed accepts the existing Program by Weight open command");
        volumes.configureScale(armProgram(360), false);
        require(session() == Program::Armed && volumes.scaleStatus()[3] == 2, "Timed arms with actual mode readback");
        control.update({scale::Link::Ready, 500, millis()});
        step(dose);
        tareId = tare();
    }

    Program session() const { return Program(volumes.scaleStatus()[5]); }

    void report(int weight, uint32_t elapsed, Event key = Event::NONE)
    {
        testMillis += elapsed;
        control.update({scale::Link::Ready, weight, millis(), tareId});
        step(key);
    }

    void expectReboot(const DoseSettings &expected)
    {
        VolumetricsHelper reboot(preferences);
        reboot.setup();
        require(reboot.dose.ready() && reboot.dose.settings() == expected, "reboot restores the complete Timed snapshot");
    }

    void expectPreset(uint32_t duration)
    {
        control.update({scale::Link::Off, 0, millis()});
        step(dose);
        step(Event::NONE, duration - 1);
        require(observed.open(), "learned preset works offline and pours until its time cutoff");
        step(Event::NONE, 1);
        require(!observed.open(), "learned preset closes on its exact deadline");
    }
};

enum class TimedCase { NoPulses, Pulses, Zero, Overflow, PourLoss, SettleLoss, InvalidWeight, WriteFailure };

uint32_t closeTimedProgram(TimedWeightFixture &f, TimedCase scenario)
{
    if (scenario == TimedCase::NoPulses)
    {
        testMillis = 7150;
        testTimerEpochMs = int64_t(UINT32_MAX) + 1;
        f.report(359, 0);
        require(f.observed.open() && !f.group.snapshot().noFlow, "Timed learning ignores a 15-second pulse gap");
        testMillis += 11;
        f.control.update({scale::Link::Ready, 360, millis(), f.tareId});
        f.group.handleState(f.group.sample(), millis());
        testMillis += 7; // The valve's applied closure, not the decision time, ends learning.
        f.applyValve();
        return 15069;
    }
    if (scenario == TimedCase::PourLoss)
    {
        testMillis += 500;
        f.control.update({scale::Link::Scanning, 0, millis()});
        f.step();
        return 0;
    }
    if (scenario == TimedCase::Pulses)
        f.flow(250); // Neither the old target nor the pulse count determines the new target.
    if (scenario == TimedCase::Overflow)
        testTimerEpochMs = int64_t(UINT32_MAX) + 1; // Valid low word, unrepresentable duration.
    const uint32_t duration = scenario == TimedCase::Zero ? 0 : 1;
    f.report(360, duration);
    return duration;
}

void settleTimedProgram(TimedWeightFixture &f, TimedCase scenario)
{
    if (scenario == TimedCase::SettleLoss)
    {
        // Even a plausible ready reading cannot hide a gap during settlement.
        testMillis += 1500;
        scale::Sample recovered{scale::Link::Ready, 361, millis(), f.tareId};
        recovered.interrupted = true;
        f.control.update(recovered);
        f.step();
    }
    else if (scenario == TimedCase::NoPulses)
    {
        // Fresh but moving readings delay settlement. At five seconds the
        // final reading validates the shot without changing its duration.
        for (int i = 0; i < 5; ++i)
            f.report(i % 2 ? 370 : 361, 900);
        f.report(375, 499);
        require(f.control.owns(f.number), "a moving weight is still settling at 4999 ms");
        f.report(365, 1);
    }
    else if (f.session() == Program::Saving)
        f.report(scenario == TimedCase::InvalidWeight ? 415 : 361, 1500);
}
} // namespace

void timedWeightProgramming()
{
    using Case = TimedCase;
    for (auto scenario : {Case::NoPulses, Case::Pulses, Case::Zero, Case::Overflow, Case::PourLoss,
                          Case::SettleLoss, Case::InvalidWeight, Case::WriteFailure})
    {
        TimedWeightFixture f;
        const auto duration = closeTimedProgram(f, scenario);
        f.save();
        require(!f.observed.open() && f.volumes.dose.settings() == f.previous && testBlobs.at(f.doseKey) == f.persisted,
                "closure alone never replaces the old dose");
        settleTimedProgram(f, scenario);
        if (scenario == Case::WriteFailure)
            testFailWriteKey = f.doseKey;
        f.save();
        testFailWriteKey.clear();
        testTimerEpochMs = 0;

        const bool saved = scenario == Case::NoPulses || scenario == Case::Pulses;
        auto expected = f.previous;
        if (saved)
            expected.targets[unsigned(f.dose)] = duration;
        require(f.session() == (saved ? Program::Saved : Program::Failed) && !f.state.programming.busy() &&
                    f.volumes.dose.settings() == expected && !f.volumes.getFlowMeterSetting(f.dose),
                "only a validated timed result replaces the target and never reads back as pulses");
        for (const auto &group : f.volumes.dose.settings().corrections)
            for (const auto &correction : group)
                require(correction.empty(), "Timed programming never learns a weight correction");
        if (!saved)
            require(testBlobs.at(f.doseKey) == f.persisted, "failure preserves the exact prior snapshot");
        if (scenario == Case::PourLoss)
            expectDiagnostic(Code::ScaleAborted, f.number, int32_t(ScaleAbort::LinkLost));
        else if (scenario == Case::SettleLoss || scenario == Case::InvalidWeight)
            expectDiagnostic(Code::ScaleAborted, f.number, int32_t(ScaleAbort::InvalidSettlement));
        else if (scenario == Case::Zero || scenario == Case::Overflow)
            expectDiagnostic(Code::ScaleAborted, f.number, int32_t(ScaleAbort::InvalidDuration));

        f.expectReboot(expected);
        if (saved)
            f.expectPreset(duration);
    }
    journal.clear();
}

void timedWeightCancel()
{
    for (const bool stopKey : {true, false})
    {
        TimedWeightFixture f;
        f.report(359, 250);
        require(f.observed.open(), "the program is still pouring below its weight target");
        if (!stopKey)
        {
            f.volumes.configureScale(cancelProgram, true);
            require(f.volumes.scaleStatus()[2] == 0, "app cancel is accepted during the pour");
        }
        f.report(360, 7, stopKey ? Event::CONTINUOUS : Event::NONE);
        require(!f.observed.open() && f.session() == Program::Failed && !f.state.programming.busy(),
                "STOP or cancel takes precedence over a target arriving on that pass");
        f.report(361, 1500);
        f.save();
        require(f.volumes.dose.settings() == f.previous && testBlobs.at(f.doseKey) == f.persisted,
                "later weight reports cannot save a canceled program");
        require(!journal.entries().size, "operator cancellation does not emit a scale error");
    }
}

void timedWeightAmbiguousWrite()
{
    for (const bool durable : {false, true})
    {
        TimedWeightFixture f;
        constexpr uint32_t learnedMs = 617;
        f.report(360, learnedMs);
        f.report(361, 1500);
        require(f.session() == Program::Saving, "the settled result is ready for flash");
        testFailReadKey = f.doseKey;
        (durable ? testFailAckKey : testFailWriteKey) = f.doseKey;
        f.save();
        testFailReadKey.clear();
        testFailAckKey.clear();
        testFailWriteKey.clear();

        auto expected = f.previous;
        if (durable)
            expected.targets[unsigned(f.dose)] = learnedMs;
        require(f.session() == Program::Failed && !f.state.programming.busy() && !f.volumes.dose.ready() &&
                    f.volumes.dose.settings() == f.previous && testStoredDose(unsigned(f.dose)) == expected.targets[unsigned(f.dose)],
                "the durable outcome is independent of the failed acknowledgement and live readback stays unchanged");
        f.step(f.dose, 4999);
        f.save();
        require(!f.observed.open() && !f.volumes.dose.ready(), "presets stay blocked before the idle reload deadline");
        f.step(Event::NONE, 1);
        f.save();
        require(f.volumes.dose.ready() && f.volumes.dose.settings() == expected && f.session() == Program::Failed,
                "the idle reload restores the complete durable snapshot without retroactively acknowledging the save");
        f.expectReboot(expected);
    }
    journal.clear();
}

// Two groups: a program result waits for flash while group two pours, and group one starts nothing until then.
void programResultBlocksItsGroup()
{
    using scale::Program;
    StateMachineFixture m;
    m.history.load(m.preferences);
    auto &control = m.volumes.scale;
    const auto session = [&] { return Program(m.volumes.scaleStatus()[5]); };
    m.volumes.writeFlowMeterSetting(doseKeys[0], 4);
    m.volumes.writeFlowMeterSetting(doseKeys[1], 3);
    m.volumes.configureScale(openProgram, false);
    m.volumes.configureScale(armProgram(181), false);
    m.tick(Event::NONE, Event::CONTINUOUS);
    require(m.state.groupTwo.open(), "group two pours continuously");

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
    require(m.state.groupOne.open() && session() == Program::Running, "group one pours the program shot");
    m.tick(Event::NONE, Event::CONTINUOUS_HELD);
    require(!m.state.groupTwo.open() && m.state.programming.keypad() == ProgrammingTarget::NONE,
            "a hold stops continuous water but cannot claim programming during a weighed shot");
    m.tick(Event::NONE, Event::CONTINUOUS);
    for (int i = 0; i < 5; ++i)
        weigh(100, 1000);
    m.pulses(1, 9);
    weigh(181, 100);
    weigh(181, 0, Event::CONTINUOUS);
    require(session() == Program::Saving && control.owns(1) && m.handler.snapshot().scalePhase == scale::Phase::Settling,
            "STOP cannot discard the closing weight");
    require(m.volumes.scaleEnabled() && scale::Link(m.volumes.scaleStatus()[4]) == scale::Link::Ready,
            "the scale stays connected while the closing weight settles");
    weigh(181, 1500);
    require(!m.state.groupOne.open() && m.state.groupTwo.open() && session() == Program::Saving &&
                m.volumes.getFlowMeterSetting(doseKeys[0]) == 4,
            "the settled result waits for flash while group two pours");

    for (Event key : {doseKeys[0], doseKeys[1], doseKeys[2], doseKeys[3], Event::CONTINUOUS, Event::AUTO_BACKFLUSH})
    {
        weigh(181, 100, key);
        require(!m.state.groupOne.open() && !control.owns(1) && m.state.groupOne.button() == Event::NONE &&
                    m.state.groupTwo.open() && session() == Program::Saving,
                "group one ignores dose and backflush commands until its program result is saved");
    }

    m.tick(Event::AUTO_BACKFLUSH, Event::CONTINUOUS);
    require(!m.state.groupOne.open() && !m.state.groupTwo.open() && session() == Program::Saved &&
                m.volumes.getFlowMeterSetting(doseKeys[0]) == 9,
            "a chord on the flash-write pass cannot reopen group one when group two closes");
    m.tick();
    require(!m.state.groupOne.open(), "the ignored chord is not replayed after saving");
    m.tick(doseKeys[1]);
    require(m.state.groupOne.open(), "then group one's dose key works");
    m.pulses(1, 3);
    m.tick(Event::NONE, Event::NONE, false, 5000);
    require(!m.state.groupOne.open(), "and stops at its dose");
    const auto &log = m.history.entries();
    const auto &program = log.records[1], &dose = log.records[3];
    require(shots::newest(log) == 3 && program.group == 1 && program.flags == (shots::ByWeight | shots::Programming) &&
                program.weight == 181 && log.records[2].group == 2 && dose.group == 1 &&
                dose.button == uint8_t(doseKeys[1]) && dose.flags == 0 && dose.pulses == 3,
            "both shots on group one are recorded, the program shot with its settled weight");
    m.tick(Event::AUTO_BACKFLUSH);
    require(m.state.groupOne.open() && m.state.groupOne.button() == Event::AUTO_BACKFLUSH,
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
            require(!f.observed.open(), "unset doseKeys and idle held events must not start water");
            require(f.volumes.writeFlowMeterSetting(dose, 7), "seed dose");
            f.flow(20);
            f.step(dose);
            require(f.observed.open(), "configured dose starts");
            f.step(Event::CONTINUOUS_HELD);
            require(f.observed.open() && f.state.programming.keypad() == ProgrammingTarget::NONE,
                    "held during a volumetric dose does not select programming");
            f.flow(6);
            f.step();
            require(f.observed.open(), "dose remains active one pulse below its target");
            f.flow(1);
            f.step();
            require(!f.observed.open(), "dose stops at its exact target, excluding idle pulses");
            f.flow(30);
            f.step(dose);
            f.flow(9);
            f.step(dose);
            require(!f.observed.open(), "overshoot stops without restarting on a dose event");
            f.step(dose);
            f.flow(2);
            f.step(Event::CONTINUOUS);
            require(!f.observed.open() && f.volumes.getFlowMeterSetting(dose) == 7,
                    "manual cancellation must retain the dose");
        }
}

void continuousAndOwnership()
{
    GroupFixture f;
    f.step(Event::CONTINUOUS);
    f.flow(100);
    f.step(Event::LEFT_SINGLE_ESPRESSO);
    require(f.observed.open(), "dose events do not replace an active continuous extraction");
    f.step(Event::CONTINUOUS);
    require(!f.observed.open(), "second continuous event stops");
    f.select();
    f.step(Event::CONTINUOUS_HELD);
    require(!f.observed.open(), "held alone cannot choose a dose");
    f.step(Event::AUTO_BACKFLUSH);
    require(!f.observed.open() && f.state.programming.keypad() == f.own,
            "backflush is blocked during selection");
    f.step(Event::CONTINUOUS);
    require(!f.observed.open() && f.state.programming.keypad() == ProgrammingTarget::NONE,
            "continuous cancels idle selection without starting water");

    for (ProgrammingTarget other : {ProgrammingTarget::GROUP_TWO, ProgrammingTarget::TEA})
    {
        require(f.volumes.programming.claim(other), "reserve other owner");
        f.step(Event::AUTO_BACKFLUSH);
        require(!f.observed.open(), "backflush cannot take another programming owner");
        f.step(Event::CONTINUOUS);
        f.step(Event::CONTINUOUS_HELD);
        require(f.observed.open() && f.state.programming.keypad() == other,
                "held continuous cannot take another programming owner");
        f.group.stop();
        require(!f.observed.open() && f.state.programming.keypad() == other,
                "public stop preserves another owner's programming");
        require(f.volumes.writeFlowMeterSetting(doseKeys[0], 3), "seed other-owner dose");
        f.step(doseKeys[0]);
        f.flow(3);
        f.step();
        require(!f.observed.open() && f.state.programming.keypad() == other,
                "normal dose finishes independently of another programming owner");
        f.volumes.programming.release(other);
    }
    f.step(Event::CONTINUOUS);
    f.volumes.programming.claim(ProgrammingTarget::GROUP_TWO);
    f.step(Event::CONTINUOUS);
    require(!f.observed.open() && f.state.programming.keypad() == ProgrammingTarget::GROUP_TWO,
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
            require(f.observed.open() && f.state.programming.keypad() == f.own,
                    "unset dose can acquire programming ownership");
            f.flow(11);
            f.step(Event::CONTINUOUS_HELD);
            require(f.observed.open() && f.state.programming.keypad() == f.own,
                    "learning ignores old target and held continuous");
            f.step(Event::CONTINUOUS);
            f.save(); // The loop saves after the valve has closed.
            require(!f.observed.open() && f.state.programming.keypad() == ProgrammingTarget::NONE,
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
            require(f.observed.open(), "learning outlasts the previously saved target");
            f.group.stop();
            require(!f.observed.open() && f.state.programming.keypad() == ProgrammingTarget::NONE &&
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
                require(!f.observed.open() && f.state.programming.keypad() == ProgrammingTarget::NONE,
                        "a pending keypad result reserves programming until persistence");
                f.save();
                require(!f.observed.open() && f.state.programming.keypad() == ProgrammingTarget::NONE &&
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
        require(f.observed.open(), "backflush starts every extraction phase");
        f.step(Event::CONTINUOUS_HELD, 9999);
        require(f.observed.open() && f.state.programming.keypad() == ProgrammingTarget::NONE,
                "backflush has priority over held programming");
        f.step(Event::LEFT_SINGLE_ESPRESSO, 1);
        require(!f.observed.open(), "backflush extraction ends at ten seconds");
        if (cycle < 5)
        {
            f.step(Event::AUTO_BACKFLUSH, 4999);
            require(!f.observed.open(), "backflush pause remains off before five seconds");
            f.step(Event::NONE, 1);
            require(f.observed.open(), "backflush pause ends at five seconds");
        }
    }
    f.step(Event::NONE, 5000);
    require(!f.observed.open(), "fifth backflush extraction ends the sequence");
    f.step(Event::CONTINUOUS);
    require(f.observed.open(), "ordinary operation resumes after completed backflush");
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
            require(!f.observed.open(), "stop cancels both phases permanently");
        }

    require(f.volumes.writeFlowMeterSetting(doseKeys[0], 2), "seed a two-pulse dose");
    f.step(doseKeys[0]);
    f.flow(1);
    f.step(Event::AUTO_BACKFLUSH);
    require(f.observed.open() && f.state.groupOne.button() == doseKeys[0],
            "a backflush chord below target leaves the active dose unchanged");
    f.flow(1);
    f.step(Event::AUTO_BACKFLUSH);
    require(!f.observed.open() && f.state.groupOne.button() == Event::NONE,
            "a backflush chord on the target pulse must not prevent the dose from stopping");
    f.step();
    require(!f.observed.open(), "ignored backflush chords are not replayed once the group is idle");
    f.step(Event::AUTO_BACKFLUSH);
    require(f.observed.open() && f.state.groupOne.button() == Event::AUTO_BACKFLUSH,
            "a fresh chord starts backflush when the group is idle");
    f.step(Event::NONE, 10000);
    f.volumes.programming.claim(ProgrammingTarget::GROUP_TWO);
    f.step(Event::CONTINUOUS);
    f.step(Event::NONE, 5000);
    require(!f.observed.open() && f.state.programming.keypad() == ProgrammingTarget::GROUP_TWO,
            "backflush cancellation preserves another group's programming selection");
    f.step(Event::CONTINUOUS);
    require(f.state.programming.keypad() == ProgrammingTarget::GROUP_TWO && f.observed.open(),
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
            require(f.observed.open(), "pre-start pulse excluded; post-start pulse below target");
            f.flow(1);
            f.step(Event::CONTINUOUS);
            require(!f.observed.open() && f.volumes.getFlowMeterSetting(dose) == 2,
                    "last pulse with normal STOP stops without changing the dose");

            require(f.volumes.writeFlowMeterSetting(dose, 5), "seed distinct prior learning dose");
            f.select();
            f.flow(1);
            f.step(dose);
            f.flow(1);
            f.step();
            require(f.observed.open(), "post-start pulse leaves learning active");
            f.flow(1); // Final pulse and save are processed in the same loop.
            f.step(Event::CONTINUOUS);
            f.save(); // The loop saves after the valve has closed.
            require(!f.observed.open() && f.state.programming.keypad() == ProgrammingTarget::NONE &&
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
            require(f.observed.open(), "idle pulses after save cannot complete the next dose");
            f.flow(1);
            f.step();
            require(f.observed.open(), "next dose still needs its own second pulse");
            f.flow(1);
            f.step();
            require(!f.observed.open(), "next dose stops at its own exact pulse count");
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
                if (f.observed.open() != expected)
                    throw std::runtime_error("backflush group=" + std::to_string(number) +
                                             " cycle=" + std::to_string(cycle) +
                                             " phase=" + (active ? "extract" : "pause") +
                                             " elapsed=" + std::to_string(elapsed) +
                                             " expected active=" + std::to_string(expected) +
                                             " actual=" + std::to_string(f.observed.open()));
            }
        };
        for (int cycle = 1; cycle <= 5; ++cycle)
        {
            require(f.observed.open(), "rollover backflush starts each of five extractions");
            checkPhase(10000, true, cycle == 1 && !wrapDuringPause, cycle);
            if (cycle < 5)
                checkPhase(5000, false, cycle == 1 && wrapDuringPause, cycle);
        }
        f.step(Event::NONE, 5000);
        require(!f.observed.open(), "rollover backflush ends after fifth extraction");
        f.step(Event::CONTINUOUS);
        require(f.observed.open(), "normal operation resumes after rollover backflush");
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

void learningStopBoundary(int number, uint32_t start)
{
    for (uint32_t gap : {14999u, 15000u, 15001u})
    {
        GroupFixture f(number);
        f.history.load(f.preferences);
        testMillis = start;
        require(f.volumes.writeFlowMeterSetting(doseKeys[0], 77), "seed previous dose");
        f.select();
        f.step(doseKeys[0]);
        f.flow(3);
        f.step();
        f.step(Event::NONE, 14990);
        require(f.observed.open(), "learning is still active before the deadline");
        testMillis += gap - 14990;
        f.flow(1);
        f.step(Event::CONTINUOUS);
        const auto shot = lastShot(f);
        require(!f.observed.open() && f.state.programming.keypad() == ProgrammingTarget::NONE && shot.pulses == 4,
                "STOP releases learning and records the fourth interrupt on the same pass");
        require(f.volumes.getFlowMeterSetting(doseKeys[0]) == 4 && shot.outcome == uint8_t(shots::Outcome::Stopped),
                "learning STOP saves the count regardless of a prior gap");
    }
}

void weightedLearningGap(int number)
{
    {
        journal.clear();
        GroupFixture f(number);
        require(f.volumes.writeFlowMeterSetting(doseKeys[0], 80), "seed previous dose");
        auto &control = f.volumes.scale;
        f.volumes.configureScale(openProgram, false);
        f.volumes.configureScale(armProgram(360), false);
        control.update({scale::Link::Ready, 50, millis()});
        f.step(doseKeys[0]);
        const auto tare = f.tare();
        f.flow(100);
        control.update({scale::Link::Ready, 359, ++testMillis, tare});
        f.step();
        f.flow(10);
        control.update({scale::Link::Ready, 358, ++testMillis, tare, 358, 360});
        f.step();
        require(!f.observed.open(), "a peak in a batch must cut water");
        for (int i = 0; i < 2; ++i)
        {
            testMillis += 750;
            control.update({scale::Link::Ready, 360, millis(), tare});
            f.step();
        }
        f.save();
        require(scale::Program(f.volumes.scaleStatus()[5]) == scale::Program::Saved &&
                    f.volumes.getFlowMeterSetting(doseKeys[0]) == 110,
                "a batch peak at the target teaches the pulses of that pass");
        require(!journal.entries().size, "an accepted batch peak never reports a scale failure");
    }
    for (uint32_t cutoff : {18000u, 15000u, 14999u, 10000u})
    {
        GroupFixture f(number);
        f.history.load(f.preferences);
        require(f.volumes.writeFlowMeterSetting(doseKeys[0], 80), "seed previous weighted dose");
        auto &control = f.volumes.scale;
        f.volumes.configureScale(openProgram, false);
        f.volumes.configureScale(armProgram(360), false);
        control.update({scale::Link::Ready, 50, millis()});
        f.step(doseKeys[0]);
        const auto tare = f.tare();
        const auto opened = testMillis;
        f.flow(1);
        const auto report = [&](int weight) {
            control.update({scale::Link::Ready, weight, millis(), tare});
            f.step();
        };
        for (uint32_t elapsed = 500; elapsed < cutoff; elapsed += 500)
        {
            testMillis = opened + elapsed;
            report(elapsed / 50);
            if (elapsed == noPulseLimit)
                require(f.observed.open() && f.group.snapshot().noFlow, "stalled weight learning warns without closing");
        }
        testMillis = opened + cutoff;
        if (cutoff == noPulseLimit || cutoff == noPulseLimit - 1)
            f.flow(1); // The second interrupt and target arrive in the same pass.
        report(360);
        testMillis += 1500;
        report(360);
        const auto shot = lastShot(f);
        const bool valid = cutoff == noPulseLimit - 1 || cutoff == noPulseLimit;
        require(!control.owns(number) && !f.state.programming.busy() &&
                    scale::Program(f.volumes.scaleStatus()[5]) == (valid ? scale::Program::Saved : scale::Program::Failed) &&
                    f.volumes.getFlowMeterSetting(doseKeys[0]) == (valid ? 2u : 80u) &&
                    shot.outcome == uint8_t(valid ? shots::Outcome::Target : shots::Outcome::Aborted),
                "teaching still needs two edges; a gap alone cannot invalidate a dose");
    }
}

void appliedFlowWindow(int number)
{
    for (unsigned delay : {0u, 1u, 2u})
    {
        StateMachineFixture m;
        m.volumes.writeFlowMeterSetting(doseKeys[0], 80);
        m.selectProgramming(number);
        auto &key = number == 1 ? m.events.groupOne : m.events.groupTwo;
        key = doseKeys[0];
        m.handler.handleState();
        m.pulses(number, 3); // Noise before the opening frame.
        m.handler.applyOutputs(m.actor);
        m.pulses(number, 10);
        testMillis += noPulseLimit - 1;
        key = Event::CONTINUOUS;
        m.handler.handleState();
        require(m.state.programming.busy(), "STOP retains ownership until the valve closes");
        if (delay == 1)
        {
            key = doseKeys[1];
            m.handler.handleState();
            require(!m.state.groupValveOpen(), "another input cannot replace a pending close");
        }
        testMillis += delay;
        m.handler.applyOutputs(m.actor);
        m.save();
        require(!m.state.programming.busy() && m.volumes.getFlowMeterSetting(doseKeys[0]) == 10,
                "learn only pulses inside the applied frame, even when closing after a gap");
    }
}

void timedCutoffWithOldFlowSample(int number)
{
    GroupFixture f(number);
    constexpr uint32_t duration = 7123;
    require(f.volumes.dose.setMode(DoseMode::Timed, true, false) == 0, "select Timed");
    f.select();
    f.step(doseKeys[0]);
    f.step(Event::CONTINUOUS, duration);
    f.save();

    f.step(doseKeys[0]);
    const auto openingSample = f.group.sample();
    f.event = Event::NONE;
    testMillis += duration - 1;
    f.group.handleState(openingSample, millis());
    require(f.observed.open(), "the timed preset stays open before its cutoff without a new meter sample");
    ++testMillis;
    f.group.handleState(openingSample, millis());
    f.applyValve();
    require(!f.observed.open(), "the group clock reaches the timed cutoff even with the original meter sample");
}

void noPulseContracts(int number)
{
    require(machineConfig.hasFlowMeters && machineConfig.noPulseLimitMs == noPulseLimit,
            "machines with flow meters warn after 15 s without a pulse");
    weightedLearningGap(number);
    const auto idle = [](GroupFixture &f) { return f.group.snapshot().button == uint8_t(Event::NONE); };
    for (uint32_t start : {1u, 0xfffff000u})
    {
        learningStopBoundary(number, start);

        // Interrupts can land between the meter snapshot and the shared machine tick.
        {
            GroupFixture split(number);
            split.volumes.writeFlowMeterSetting(doseKeys[0], 3);
            testMillis = start;
            split.event = doseKeys[0];
            const auto initial = split.group.sample();
            split.flow(1);
            split.group.handleState(initial, ++testMillis);
            split.applyValve();
            split.step();
            require(split.observed.open(), "a pulse before the handler clock is not an underflow");
            testMillis = start + 14999;
            const auto beforeEdge = split.group.sample();
            split.flow(1);
            split.group.handleState(beforeEdge, ++testMillis);
            split.step();
            require(split.observed.open(), "a timely edge after the snapshot gets its own pass");
        }

        // A gap before the first pulse or inside a burst cannot override a target.
        for (bool first : {true, false})
        {
            GroupFixture burst(number);
            burst.history.load(burst.preferences);
            testMillis = start;
            require(burst.volumes.writeFlowMeterSetting(doseKeys[0], 100), "seed burst dose");
            burst.step(doseKeys[0]);
            if (!first)
                burst.flow(1);
            testMillis += noPulseLimit;
            burst.flow(first ? 100 : 99);
            burst.step();
            const auto shot = lastShot(burst);
            require(!burst.observed.open() && shot.outcome == uint8_t(shots::Outcome::Target) && shot.pulses == 100,
                    "a delayed burst can finish the shot normally");
        }

        GroupFixture f(number);
        f.history.load(f.preferences);
        testMillis = start;

        // A dose that never sees a pulse: dead flow meter.
        require(f.volumes.writeFlowMeterSetting(doseKeys[0], 100), "seed a dose");
        f.step(doseKeys[0]);
        f.step(Event::NONE, noPulseLimit - 1);
        require(f.observed.open() && !f.group.snapshot().noFlow, "no warning at 14999 ms without a pulse");
        f.step(Event::NONE, 1);
        require(f.observed.open() && f.group.snapshot().noFlow, "a dose without any pulse warns at 15000 ms");
        f.step(Event::CONTINUOUS);
        require(idle(f) && !f.group.snapshot().noFlow, "STOP ends the dose and clears the warning");
        auto shot = lastShot(f);
        require(shot.outcome == uint8_t(shots::Outcome::Stopped) && shot.durationTenths == 150 && shot.pulses == 0 &&
                    shot.targetPulses == 100 && shot.flags == 0 && shot.button == 0,
                "the shot record says manually stopped");
        require(f.volumes.getFlowMeterSetting(doseKeys[0]) == 100, "a stopped dose keeps its setting");

        // A timely pulse restarts the timer at the interrupt, not the following loop.
        f.step(doseKeys[0]);
        testMillis += 10001;
        f.flow(1);
        f.step();
        f.step(Event::NONE, noPulseLimit - 1);
        require(f.observed.open(), "14999 ms after the last pulse the dose still runs");
        f.flow(1);
        f.step(Event::NONE, 1);
        require(f.observed.open(), "a pulse at 14999 ms counts even when first observed at 15000 ms");
        f.step(Event::NONE, noPulseLimit - 2);
        require(f.observed.open(), "the limit counts from the newest pulse");
        f.step(Event::NONE, 1);
        require(f.observed.open() && f.group.snapshot().noFlow, "15000 ms after the last pulse, warn but keep dispensing");
        f.flow(1);
        f.step();
        require(f.observed.open() && !f.group.snapshot().noFlow, "a new pulse clears the active warning");
        f.step(Event::CONTINUOUS);
        shot = lastShot(f);
        require(shot.outcome == uint8_t(shots::Outcome::Stopped) && shot.durationTenths == 400 && shot.pulses == 3,
                "a manually stopped dose records its pulses and duration");

        // Continuous has no limit, with or without flow.
        f.step(Event::CONTINUOUS);
        f.step(Event::NONE, 240000);
        require(f.observed.open(), "a continuous shot without any pulse is never cut off");
        f.flow(1);
        f.step(Event::NONE, 240000);
        require(f.observed.open(), "a continuous shot with stalled flow is never cut off");
        f.step(Event::CONTINUOUS);
        require(!f.observed.open(), "STOP ends the continuous shot");
        shot = lastShot(f);
        require(shot.outcome == uint8_t(shots::Outcome::Stopped) && shot.button == uint8_t(Event::CONTINUOUS),
                "STOP is recorded as stopped, not aborted");

        // A learning shot warns the same way and can still be saved with STOP.
        f.select();
        f.step(doseKeys[1]);
        f.flow(2);
        f.step();
        f.step(Event::NONE, noPulseLimit - 1);
        require(f.observed.open() && f.state.programming.keypad() == f.own, "learning runs at 14999 ms without a pulse");
        f.step(Event::NONE, 1);
        require(f.observed.open() && f.state.programming.keypad() == f.own && f.group.snapshot().noFlow,
                "learning warns at 15000 ms without a pulse and retains programming ownership");
        f.step(Event::CONTINUOUS);
        const auto before = testStorage;
        shot = lastShot(f);
        require(testStorage != before, "the learned dose and shot are recorded in flash");
        require(shot.outcome == uint8_t(shots::Outcome::Stopped) && shot.flags == shots::Programming && shot.pulses == 2,
                "the learning shot is recorded as manually stopped");
        require(f.volumes.getFlowMeterSetting(doseKeys[1]) == 2 && testStoredDose(1) == 2,
                "STOP saves the learned dose after the warning");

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
            require(f.observed.open(), "flowing extraction survives until 119999 milliseconds");
            f.flow(1);
            f.step(Event::NONE, 1);
            require(f.observed.open(), "steady flow has no cutoff at 120000 milliseconds");
            f.step(Event::CONTINUOUS);
            f.save();
            require(!f.observed.open() && f.state.programming.keypad() == ProgrammingTarget::NONE,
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
        require(f.observed.open() && f.state.programming.keypad() == f.own, "10 s without a pulse does not stop learning");
        f.step(Event::CONTINUOUS);
        f.save();
        require(!f.observed.open() && f.state.programming.keypad() == ProgrammingTarget::NONE &&
                    f.volumes.getFlowMeterSetting(doseKeys[0]) == 2,
                "manual stop saves the learned dose after stalled flow");

        // A weight dose stops at its weight, never for missing pulses.
        auto &control = f.volumes.scale;
        f.enableWeight(brew);
        control.update({scale::Link::Ready, 50, millis()});
        f.step(doseKeys[3]);
        const auto tare = f.tare();
        for (uint32_t elapsed = 0; elapsed <= noPulseLimit + 5000; elapsed += 500)
        {
            testMillis += 500;
            control.update({scale::Link::Ready, 100, millis(), tare});
            f.step();
        }
        require(f.observed.open() && control.owns(number) && !f.group.snapshot().noFlow,
                "a normal weight dose runs without a flow-meter warning");
        f.step(Event::CONTINUOUS);
        require(f.volumes.dose.setMode(DoseMode::Volumetric, true, false) == 0, "confirm volumetric mode");
    }
}
} // namespace

void prolongedGroupExtractions()
{
    for (int number : activeGroups)
    {
        appliedFlowWindow(number);
        timedCutoffWithOldFlowSample(number);
        noPulseContracts(number);
    }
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
    require(!f.volumes.scaleEnabled() && !control.required(Event::CONTINUOUS, number), "volumetric mode leaves the scale off");
    require(send(1) == 0 && state() == Calibration::Armed && v.doseStatus()[4] == number && f.volumes.scaleEnabled() &&
                control.required(Event::CONTINUOUS, number) && !control.required(doseKeys[0], number) &&
                !control.required(Event::CONTINUOUS, other),
            "arming connects the scale and claims only this group's Continuous key");
    f.volumes.configureScale(openProgram, false);
    require(f.volumes.scaleStatus()[2] == 1, "a program-by-weight session waits for calibration");
    f.volumes.configureScale(armProgram(9), false);
    require(f.volumes.scaleStatus()[2] == 3, "an invalid weight remains invalid during calibration");
    f.volumes.configureScale(armProgram(181), false);
    require(f.volumes.scaleStatus()[2] == 1 && state() == Calibration::Armed && v.doseStatus()[4] == number,
            "a valid program target reports busy without changing calibration");
    journal.clear();
    testMillis += scale::sessionTimeoutMs - 1;
    control.update({scale::Link::Scanning, 0, millis()});
    require(state() == Calibration::Armed, "an armed calibration lasts two minutes");
    testMillis += 1;
    control.update({scale::Link::Scanning, 0, millis()});
    require(state() == Calibration::Failed && !f.volumes.scaleEnabled(), "an unused calibration times out");
    require(!journal.entries().size, "routine calibration expiry is not an error");
    f.volumes.configureScale(openProgram, false);
    require(send(1) == 1, "calibration waits for a program-by-weight session");
    testMillis += scale::sessionTimeoutMs;
    control.update({scale::Link::Scanning, 0, millis()});
    require(send(1) == 0, "an ended program session no longer blocks calibration");
    control.update({scale::Link::Ready, 50, millis()});
    require(!control.begin(other, Event::CONTINUOUS, millis(), false), "only the armed group can claim the scale with Continuous");
    require(state() == Calibration::Armed, "another group's shot keeps the calibration armed");
    require(f.volumes.dose.setMode(DoseMode::BrewByWeight, true, false) == 1 && state() == Calibration::Armed,
            "an armed calibration blocks a mode change");
    require(send(0) == 0 && state() == Calibration::Idle, "cancel disarms");

    require(send(1) == 0, "arm before the first reading");
    scale::Sample lost{scale::Link::Scanning, 0, millis()};
    lost.interrupted = true;
    control.update(lost);
    require(state() == Calibration::Failed, "a first reading followed by loss within one poll disarms calibration");
    expectDiagnostic(Code::ScaleSessionFailed, number, 2);
    for (auto loss : {scale::Link::Scanning, scale::Link::Stale, scale::Link::Ready})
    {
        control.update({scale::Link::Off, 0, millis()});
        require(send(1) == 0, "a new calibration can wait for discovery");
        control.update({scale::Link::Scanning, 0, millis()});
        control.update({scale::Link::Connecting, 0, millis()});
        control.update({scale::Link::Ready, 50, millis()});
        require(state() == Calibration::Armed, "initial connection keeps calibration armed");
        const auto at = millis();
        if (loss == scale::Link::Ready) testMillis += scale::staleAfterMs;
        control.update({loss, 50, at});
        require(state() == Calibration::Failed && !f.state.programming.busy(),
                "losing a ready scale disarms calibration and releases programming");
        control.update({scale::Link::Ready, 50, millis()});
        require(state() == Calibration::Failed && !control.required(Event::CONTINUOUS, number),
                "reconnecting cannot reclaim Continuous without a new arm");
    }
    require(f.volumes.dose.setMode(DoseMode::BrewByWeight, true, false) == 0 &&
                f.volumes.dose.setWeightTarget(0, 190, false) == 0, "configure one weight dose for the calibration scenario");
    require(send(1) == 0, "calibration can arm with an already connected scale");
    f.step(doseKeys[1]);
    require(!control.tareRequest() && state() == Calibration::Armed, "an unset weight dose cannot start or cancel calibration");
    require(control.begin(number, doseKeys[0], millis(), true) && !control.calibrating(),
            "a dose key does not start the armed calibration");
    control.release(number);
    ++scale::Sample::generation;
    control.update({scale::Link::Ready, 50, millis()});
    require(state() == Calibration::Failed, "a fast reconnect between polls cannot resume calibration");
    require(f.volumes.dose.setMode(DoseMode::Volumetric, true, false) == 0, "confirm volumetric mode");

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
        require(state() == Calibration::Running && !f.observed.open(), "Continuous on the armed group starts taring");
        tare = f.tare();
    };
    // Save a new calibration after a failed boot open, before the first idle retry.
    testStorage["FM_PPL_" + std::to_string(other)] = 1777;
    testFailOpen = true;
    v.setup();
    testFailOpen = false;
    const auto recoveryAt = testMillis + 5000;
    require(v.writeTeaWaterSetting(3100), "confirm tea before calibration recovery");
    start();
    require(send(1) == 1, "a running calibration cannot be armed again");
    f.flow(399);
    weigh(1999);
    require(f.observed.open(), "keep filling the bowl below 200 g");
    f.flow(1);
    weigh(2003);
    require(!f.observed.open() && state() == Calibration::Settling, "close at 200 g and wait for the drip");
    require(send(0) == 1 && state() == Calibration::Settling, "cancel cannot discard a full bowl");
    f.flow(20); // Settlement changes the weight, never the closed valve's count.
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
    journal.clear();
    testFailReadKey = perLitreKey;
    testMillis = recoveryAt;
    f.save();
    testFailReadKey.clear();
    const auto status = v.doseStatus();
    const auto otherSlot = 13 + 2 * (other - 1);
    require(perLitre() == 1990 && (status[otherSlot] | (status[otherSlot + 1] << 8)) == 1777 && journal.entries().size == 0,
            "idle recovery reads the other calibration and skips the newly saved one");
    const auto &usage = f.handler.usageCounters().values().groups[number - 1];
    require(usage[size_t(usage::Group::Pulses)] == 400 && usage[size_t(usage::Group::ValveMs)] == 200 &&
                usage[size_t(usage::Group::Continuous)] == 0 && usage[size_t(usage::Group::Extractions)] == 0,
            "calibration counts valve time and pulses before closure, but never counts as a drink");

    start();
    for (unsigned elapsed = 500; elapsed < noPulseLimit; elapsed += 500)
        weigh(elapsed / 10, 500);
    require(f.observed.open() && !f.group.snapshot().noFlow, "calibration times from water opening, not tare");
    weigh(1500, 500);
    require(f.observed.open() && f.group.snapshot().noFlow, "a gap warns without stopping calibration");
    f.flow(400);
    weigh(2000, 0);
    weigh(2000, 1500);
    f.save();
    require(!f.observed.open() && !control.owns(number) && state() == Calibration::Saved &&
                testStorage.at(perLitreKey) == 2000 && perLitre() == 2000,
            "calibration can save valid measurements after the warning");

    start();
    f.flow(1);
    weigh(2000);
    require(state() == Calibration::Failed && perLitre() == 2000, "one edge cannot calibrate a meter");

    start();
    f.flow(400);
    weigh(2000);
    for (int i = 1; i <= 10; ++i) weigh(2000 + 5 * i, 500);
    f.save();
    require(state() == Calibration::Failed && perLitre() == 2000 && testStorage.at(perLitreKey) == 2000,
            "five seconds of moving weight cannot replace the meter calibration");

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
        require(!f.observed.open() && !control.owns(number) && state() == Calibration::Failed &&
                    testStorage.at(perLitreKey) == 2000 && perLitre() == 2000,
                "STOP, cancel, a removed bowl, an impossible count and a failed write keep the old calibration");
    }
}
} // namespace

void calibration()
{
    for (int group : activeGroups)
    {
        StateMachineFixture m;
        const auto token = prepareCalibration(m, group);
        m.handler.applyOutputs(m.actor);
        m.pulses(group, 400);
        testMillis += noPulseLimit - 1;
        m.volumes.scale.update({scale::Link::Ready, 2000, millis(), token});
        m.handler.handleState();
        ++testMillis;
        m.handler.applyOutputs(m.actor);
        require(m.volumes.scale.calibrationState() == doses::Calibration::Settling && m.state.programming.busy(),
                "a gap expiring in the closing frame does not prevent calibration settlement");
        require(!m.handler.cleaningStatus().sinceCleaning[group - 1], "a 15-second calibration pour never qualifies for cleaning");
        calibrationOf(group);
    }
}

void weightShotRecords()
{
    StateMachineFixture m;
    m.history.load(m.preferences);
    auto &control = m.volumes.scale;
    m.enableWeight(brew);
    uint32_t tare = 0;
    const auto weigh = [&](int tenths, unsigned ms) {
        testMillis += ms;
        control.update({scale::Link::Ready, tenths, millis(), tare});
        m.tick(Event::NONE, Event::NONE, false, 0);
    };
    const auto start = [&] {
        control.update({scale::Link::Ready, 1200, millis(), tare});
        m.tick(doseKeys[2]);
        const auto activity = telemetry::encodeScale(m.handler.snapshot(), m.volumes.scaleStatus());
        require(activity[18] == 1 && activity[19] == 1, "report group one taring before water flows");
        tare = control.tareRequest();
        weigh(0, 0);
        weigh(0, 100);
        weigh(1, 50);
        require(m.state.groupOne.open(), "the weight shot runs after the tare");
        for (int i = 0; i < 6; ++i)
            weigh(100, 1000);
    };
    const auto newest = [&] { return shots::newest(m.history.entries()); };
    const auto last = [&] { return m.history.entries().records[newest() % shots::capacity]; };

    start();
    weigh(241, 100);
    require(!m.state.groupOne.open() && !newest(), "a reached shot waits for its drip before it is recorded");
    weigh(250, 600);
    weigh(250, 900);
    auto shot = last();
    require(newest() == 1 && shot.button == 2 && shot.outcome == 0 && shot.flags == shots::ByWeight && shot.durationTenths == 61 &&
                shot.weight == 250 && shot.targetTenths == 240 && shot.correction == 0,
            "record the settled weight and the 24 g target");

    // The 1 g overshoot closes the next shot 1 g early.
    start();
    weigh(231, 100);
    weigh(-1000, 600);
    shot = last();
    require(newest() == 2 && shot.weight == 231 && shot.correction == 10 && shot.targetTenths == 240,
            "without a plateau, record the weight at the stop and the correction used");

    start();
    m.tick(Event::NONE, Event::NONE, false, 1000);
    require(m.state.groupOne.open() && newest() == 2, "stale readings cannot close an attended pour");
    m.tick(Event::CONTINUOUS, Event::NONE, false, 0);
    shot = last();
    require(newest() == 3 && shot.outcome == uint8_t(shots::Outcome::Stopped) &&
                shot.weight == shots::unknownWeight && shot.durationTenths == 70,
            "STOP with a stale scale records a manual stop and leaves its weight unknown");

    // A weight dose that fails its tare pours nothing and records nothing; the next shot starts clean.
    control.update({scale::Link::Ready, 1200, millis(), tare});
    m.tick(doseKeys[2]);
    m.tick(Event::NONE, Event::NONE, false, 3000);
    require(!control.owns(1) && !m.state.groupOne.open() && newest() == 3, "a failed tare is not a shot");
    require(m.volumes.dose.setMode(DoseMode::Volumetric, true, false) == 0, "confirm volumetric mode");
    m.tick(Event::CONTINUOUS);
    m.tick(Event::CONTINUOUS, Event::NONE, false, 5000);
    shot = last();
    require(newest() == 4 && shot.button == uint8_t(Event::CONTINUOUS) && shot.outcome == uint8_t(shots::Outcome::Stopped),
            "a shot stopped by hand after a failed tare is recorded as stopped, not aborted");
}

void confirmedDoseChanges()
{
    for (int number : activeGroups)
    {
        GroupFixture f(number);
        auto &control = f.volumes.scale;
        const auto select = [&](DoseMode mode, bool confirmed = true, bool busy = false) {
            return f.volumes.dose.setMode(mode, confirmed, busy);
        };
        const auto rename = [&](unsigned i, std::string_view name, bool busy = false) {
            return f.volumes.dose.setName(i, name, busy);
        };
        const auto doses = [&]() -> const DoseSettings & { return f.volumes.dose.settings(); };
        const std::string fullName(32, 'Z');
        require(rename(0, "") == 0 && rename(1, fullName) == 0 && rename(2, "Old") == 0, "save names independently");
        require(rename(4, "Invalid") == 3 && rename(1, fullName + 'Z') == 3 && rename(1, {"a\0b", 3}) == 3,
                "reject names that do not fit their slots");
        require(rename(1, "Busy", true) == 1 && select(DoseMode(99)) == 3, "reject edits while busy and unknown modes");
        f.volumes.configureScale(openProgram, false);
        require(rename(1, "Reserved") == 1, "an open program reserves settings");
        f.volumes.configureScale(cancelProgram, false);
        require(f.volumes.setDose(2, 19, false) == 0, "program a pulse dose");
        f.step(doseKeys[2]);
        require(f.observed.open() && select(DoseMode::BrewByWeight, true, f.state.backflushSettingBusy()) == 1,
                "a running extraction blocks a confirmed mode change");
        f.flow(19);
        f.step();
        require(!f.observed.open(), "the open shot retains its original target");
        require(select(DoseMode::BrewByWeight, false) == 3 && select(DoseMode::Volumetric) == 0 && doses().targets[2] == 19,
                "canceling or reselecting preserves the existing dose");
        require(select(DoseMode::BrewByWeight) == 0 && doses().targets == DoseValues{}, "a confirmed change leaves all targets unset");
        journal.clear();
        control.update({scale::Link::Ready, 0, millis()});
        f.step(doseKeys[2]);
        require(!f.observed.open() && !control.tareRequest() && journal.entries().size == 0 &&
                    Serial.lastLine.find("dose 3 is unset") != std::string::npos,
                "an unset weight dose reports a transient notice without requesting tare");
        require(f.volumes.dose.setWeightTarget(2, 9, false) == 3 && f.volumes.dose.setWeightTarget(2, 1001, false) == 3 &&
                    f.volumes.dose.setWeightTarget(2, 240, false) == 0, "validate the active weight target");
        auto start = [&] {
            control.update({scale::Link::Ready, 50, millis()});
            f.step(doseKeys[2]);
            return f.tare();
        };
        auto weigh = [&](int weight, uint32_t id, unsigned ms) {
            testMillis += ms;
            control.update({scale::Link::Ready, weight, millis(), id});
            f.step();
        };
        auto tare = start();
        require(select(DoseMode::Volumetric) == 1 && rename(2, "Busy") == 1, "a scale owner blocks a confirmed change");
        require(f.volumes.dose.repair({}, true, false) == 1, "a scale owner also blocks confirmed repair");
        require(f.volumes.dose.setWeightTarget(2, 250, false) == 1, "an active shot keeps its weight target");
        weigh(240, tare, 50);
        weigh(252, tare, 600);
        weigh(252, tare, 900);
        require(rename(2, "House") == 0, "renaming does not reset the learned correction");
        decltype(DoseSettings::names) names{};
        names[1].fill('Z');
        names[2] = {'H', 'o', 'u', 's', 'e'};
        const auto before = testBlobWrites;
        require(select(DoseMode::Volumetric, false) == 3 && select(DoseMode::BrewByWeight) == 0 && testBlobWrites == before,
                "cancel and same-mode selection write nothing");
        tare = start();
        weigh(228, tare, 50);
        require(!f.observed.open() && control.forGroup(number).lastShotCorrection() == 12, "cancel and same-mode selection preserve learned correction");
        const auto counters = f.handler.usageCounters().values().groups;
        require(counters[number - 1][size_t(usage::Group::Extractions)] == 3, "count the three completed extractions");
        require(select(DoseMode::Volumetric) == 0 && doses().targets == DoseValues{} && select(DoseMode::BrewByWeight) == 0 && doses().targets == DoseValues{},
                "neither mode restores the old targets on return");
        require(doses().names == names && f.handler.usageCounters().values().groups == counters,
                "names and usage survive the mode changes");
        require(f.volumes.dose.setWeightTarget(2, 240, false) == 0, "reprogram the same weight");
        tare = start();
        weigh(235, tare, 50);
        require(f.observed.open(), "the old correction cannot cut off the reprogrammed dose early");
        weigh(240, tare, 50);
        require(!f.observed.open() && control.forGroup(number).lastShotCorrection() == 0, "the corrected cutoff starts over");

        VolumetricsHelper reboot{f.preferences};
        reboot.setup();
        require(reboot.dose.settings().names == names && reboot.dose.settings().targets == DoseValues{0, 0, 240, 0},
                "names and the new active targets survive boot together");
    }
}

// Two groups: a weight session on group two does not mark or hide group one's volumetric shots.
void weightSessionsAreGroupScoped()
{
    {
        StateMachineFixture both;
        auto &scale = both.volumes.scale;
        both.volumes.writeFlowMeterSetting(doseKeys[0], 7);
        both.volumes.configureScale(openProgram, false);
        both.volumes.configureScale(armProgram(181), false);
        scale.update({scale::Link::Ready, 50, millis()});
        both.tick(doseKeys[0], doseKeys[0]);
        require(scale.owns(1) && !both.state.groupValveOpen() && both.state.groupTwo.button() == Event::NONE,
                "simultaneous armed doses must not turn the second key into a volumetric pour");
    }
    StateMachineFixture m;
    m.history.load(m.preferences);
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
        require(m.state.groupTwo.open() && control.owns(2), "group two pours by weight");
        weigh(20, 100, doseKeys[0]);
        const auto activity = telemetry::encodeScale(m.handler.snapshot(), m.volumes.scaleStatus());
        require(activity[18] == 2 && activity[19] == 2, "only group two owns the weight during concurrent pours");
        for (int i = 0; i < 6; ++i)
            weigh(20, 1000);
        m.pulses(1, 7);
        weigh(20, 100);
        require(!m.state.groupOne.open() && m.state.groupTwo.open(), "group one reaches its dose first");
        const auto &log = m.history.entries();
        return log.records[shots::newest(log) % shots::capacity];
    };

    m.volumes.configureScale(openProgram, false);
    m.volumes.configureScale(armProgram(181), false);
    auto shot = pourBoth(doseKeys[1]);
    require(m.volumes.scaleStatus()[5] == uint8_t(scale::Program::Running) && shot.seq == 1 && shot.group == 1 &&
                shot.flags == 0 && shot.targetPulses == 7 && shot.outcome == uint8_t(shots::Outcome::Target),
            "a program shot on group two leaves group one's dose an ordinary shot with its target");
    m.tick(Event::NONE, Event::CONTINUOUS);

    v.configureDoses({2, 1, 1, 2}, false);
    require(v.doseStatus()[2] == 0, "arm the calibration of group two");
    shot = pourBoth(Event::CONTINUOUS);
    require(control.calibrating() && shot.group == 1 && shot.flags == 0 && shot.targetPulses == 7 && shot.seq == 3,
            "a calibration shot on group two does not keep group one's dose out of the history");

    for (int weighed : activeGroups)
    {
        StateMachineFixture both;
        both.enableWeight(brew);
        auto &scale = both.volumes.scale;
        const auto buttons = [&](Event manualKey, Event scaleKey) {
            both.tick(weighed == 1 ? scaleKey : manualKey, weighed == 2 ? scaleKey : manualKey, false, 0);
        };
        const int manualValve = weighed == 1 ? pins::RELAY_GROUP_TWO : pins::RELAY_GROUP_ONE;
        const int weighedValve = weighed == 1 ? pins::RELAY_GROUP_ONE : pins::RELAY_GROUP_TWO;
        scale.update({scale::Link::Ready, 50, millis()});
        buttons(Event::NONE, doseKeys[0]);
        const auto request = scale.tareRequest();
        for (uint32_t delay : {0u, 100u})
        {
            testMillis += delay;
            scale.update({scale::Link::Ready, 0, millis(), request});
            buttons(Event::NONE, Event::NONE);
        }
        const auto unavailable = journal.entries().totals[unsigned(Code::ScaleUnavailable)].count;
        buttons(doseKeys[0], Event::NONE);
        require(scale.owns(weighed) && !testPins[manualValve] &&
                    journal.entries().totals[unsigned(Code::ScaleUnavailable)].count == unavailable,
                "a competing preset cannot take the assigned scale and is not an error");
        buttons(Event::CONTINUOUS, Event::NONE);
        buttons(Event::CONTINUOUS_HELD, Event::NONE);
        require(scale.owns(weighed) && !both.state.programming.busy() && testPins[manualValve] && testPins[weighedValve],
                "held manual Continuous in Brew can share the pump without claiming the scale or programming");
        both.actor.scaleLost();
        require(testPins[manualValve] && testPins[weighedValve] && testPins[pins::RELAY_PUMP],
                "an asynchronous loss leaves both open valves and the shared pump running");
        scale.update({scale::Link::Scanning, 0, millis()});
        buttons(Event::NONE, Event::NONE);
        require(scale.activeGroup() == weighed && testPins[weighedValve], "offline weight still owns the shared scale");
        buttons(Event::NONE, Event::CONTINUOUS);
        require(!scale.activeGroup() && !testPins[weighedValve] && testPins[manualValve] && testPins[pins::RELAY_PUMP],
                "STOP closes only the weighed valve while the manual group needs the pump");
        buttons(Event::CONTINUOUS, Event::NONE);
        require(!testPins[manualValve] && !testPins[pins::RELAY_PUMP], "only the manual Stop ends its pump demand");
    }
}
