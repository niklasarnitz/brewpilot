#include "StateMachineFixture.h"
#include "Scenarios.h"
#include "ScaleOpening.h"
#include "input/Preset.h"
#include <esp_timer.h>
#include <utility>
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
        const bool wasOpen = std::exchange(valveOpen, observed.open());
        if (valveOpen || wasOpen)
            group.outputsApplied(group.meter.sample(), valveOpen);
    }

    void flow(unsigned count)
    {
        while (count--)
            group.meter.pulse();
    }

    uint32_t tare()
    {
        auto &control = volumes.scale;
        const auto id = control.forGroup(own == ProgrammingTarget::GROUP_ONE ? 1 : 2).tareRequest();
        require(id && !observed.open(), "valve stays closed pending hardware tare");
        require(state.settingsBlockedByOperation(), "a reserved group blocks settings while taring");
        reportScale(control, {scale::Link::Ready, 0, millis(), id});
        step();
        step(Event::NONE, 100);
        require(!observed.open(), "polling one zero twice is not stable zero");
        reportScale(control, {scale::Link::Ready, 1, millis(), id});
        step();
        require(observed.open() && !control.forGroup(own == ProgrammingTarget::GROUP_ONE ? 1 : 2).tareRequest(), "two fresh near-zero reports release water");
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
constexpr DoseValues brew{10, 361, 240, 1000};
} // namespace


void weightDoses()
{
    GroupFixture f;
    auto &control = f.volumes.scale;
    f.enableWeight(brew);
    require(f.volumes.dose.setTarget(Preset(doseKeys[1]), DoseMode::Volumetric, 1, false) != CommandResult::Ok, "inactive pulse edits are rejected");
    journal.clear();
    f.step(doseKeys[1]);
    require(!f.observed.open(), "never fall back to pulses without the scale");
    expectDiagnostic(Code::ScaleUnavailable, 1, int32_t(doseKeys[1]));
    f.step(Event::CONTINUOUS);
    require(f.observed.open() && !control.owns(1) && !control.forGroup(1).tareRequest(), "manual Continuous opens without a scale in Brew mode");
    f.step(Event::CONTINUOUS_HELD, 91000);
    require(f.observed.open() && !f.state.programming.busy(), "holding Continuous in Brew keeps manual water running");
    f.step(Event::CONTINUOUS);
    require(!f.observed.open(), "a fresh Continuous press stops the manual pour");
    journal.clear();
    scale::Sample resumed{scale::Link::Ready, 50, millis()};
    resumed.interrupted = true;
    reportScale(control, resumed);
    f.step(doseKeys[1]);
    require(!control.anyActive() && !f.observed.open(), "a gap at the start cannot authorize a tare");
    journal.clear();
    uint32_t id = 0;
    auto weight = [&](int value) { reportScale(control, {scale::Link::Ready, value, millis(), id}); };
    weight(-25);
    require(f.volumes.scale.activity(f.volumes.scaleEnabled()).groups[0].link == scale::Link::Ready, "a negative weight before a shot is not a lost scale");
    f.step(doseKeys[1]);
    require(control.owns(1) && control.forGroup(1).tareRequest() && !f.observed.open(), "a negative weight starts a tare, never water");
    f.step();
    require(control.owns(1) && !f.observed.open(), "readings before the tare cannot abort it");
    reportScale(control, {scale::Link::Ready, -(scale::zeroTenths + 1), millis(), control.forGroup(1).tareRequest()});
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
    require(!control.begin(0, doseKeys[0], millis(), ScaleControl::WeightDose{360, 0}) && !control.begin(3, doseKeys[0], millis(), ScaleControl::WeightDose{360, 0}),
            "only the two physical groups can own the scale");
    auto &channel = control.forGroup(1);
    require(channel.progress(presetFor(doseKeys[0]), 0, millis()) == ScaleControl::Progress::Abort,
            "a ready scale with no owner cannot advance a dose");
    f.step(doseKeys[1]);
    id = control.forGroup(1).tareRequest();
    require(channel.progress(Preset(5), 0, millis()) == ScaleControl::Progress::Abort,
            "an invalid preset cannot advance a dose");
    require(channel.progress(Preset::None, 0, millis()) == ScaleControl::Progress::Abort,
            "an unarmed Continuous event cannot advance a weighed shot");
    reportScale(control, {scale::Link::Ready, 0, millis(), id, -1000, 0});
    f.step();
    require(!control.owns(1) && !f.observed.open(), "cup removal aborts even during tare");
    expectDiagnostic(Code::ScaleAborted, 1, int32_t(ScaleAbort::CupRemoved));
    journal.clear();
    weight(1250);
    f.step(doseKeys[1]);
    id = control.forGroup(1).tareRequest();
    weight(0);
    f.step();
    testMillis += 100;
    reportScale(control, interruptedReading(0, id));
    f.step();
    require(!control.owns(1) && !f.observed.open(), "a reconnect at the second zero prevents water release");
    expectDiagnostic(Code::ScaleAborted, 1, int32_t(ScaleAbort::LinkLost));
    weight(1250);
    f.step(doseKeys[1]);
    id = f.tare();
    f.volumes.queueLearnedTea(200);
    f.save();
    require(!testStorage.count("T_M"), "do not write tea duration during a weight shot");
    f.step(Event::CONTINUOUS);
    f.save();
    require(testStorage.at("T_M") == 200, "save deferred tea duration after the weight shot");
    testStorage.erase("T_M");
    testMillis = UINT32_MAX - 300;
    weight(1250);
    f.step(doseKeys[1]);
    f.step(Event::AUTO_BACKFLUSH);
    require(!f.observed.open() && control.owns(1) && f.state.groupOne.button() == doseKeys[1],
            "backflush cannot replace a scale dose during tare");
    require(!control.begin(2, doseKeys[0], millis(), ScaleControl::WeightDose{360, 0}), "one cup cannot serve two groups");
    require(f.volumes.dose.setMode(DoseMode::Volumetric, false) == CommandResult::Busy, "cannot change modes during tare");
    weight(0);
    f.step();
    f.step(Event::NONE, 150);
    require(!f.observed.open(), "pre-command zero cannot open valve");
    id = control.forGroup(1).tareRequest();
    weight(-2);
    f.step();
    weight(2);
    f.step();
    weight(0);
    f.step();
    testMillis += 100;
    reportScale(control, {scale::Link::Ready, 0, millis(), id, 0, 50});
    f.step();
    require(!f.observed.open(), "an intermediate 5 g report interrupts zero stability");
    id = f.tare();
    f.flow(10);
    weight(360);
    f.step(Event::NONE, 500);
    require(f.observed.open() && f.volumes.scale.activity(f.volumes.scaleEnabled()).groups[0].tenths == 360, "36.0 g net is below 36.1 g across rollover");
    reportScale(control, {scale::Link::Ready, 360, millis(), id, 360, 361});
    f.step();
    require(!f.observed.open(), "an intermediate target crossing stops independently of pulses");
    testMillis += 600;
    weight(378);
    testMillis += 900;
    weight(381);
    testMillis += 100;
    reportScale(control, {scale::Link::Ready, 381, millis(), id, 380, 381});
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
    require(f.observed.open() && !control.forGroup(1).tareRequest(), "manual Continuous does not tare a connected scale either");
    reportScale(control, {scale::Link::Ready, -1000, millis()});
    f.step();
    require(f.observed.open(), "manual Continuous ignores scale cutoffs");
    f.step(Event::CONTINUOUS);
    weight(1200);
    f.step(doseKeys[0]);
    f.step(Event::CONTINUOUS);
    require(!control.forGroup(1).tareRequest() && !f.observed.open(), "stop cancels pending tare");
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
    reportScale(control, {scale::Link::Ready, 250, millis(), id, 240, 400});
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
    const auto session = [&] { return control.teachingState(); };
    const auto command = [&](Program kind, CommandResult result, uint16_t weight = 0) {
        require(f.volumes.dose.teach(kind, weight, false) == result, "program command result");
    };
    f.volumes.dose.setTarget(Preset(doseKeys[0]), DoseMode::Volumetric, 4, false);
    command(Program::Armed, CommandResult::Invalid, 181);
    require(!f.volumes.scaleEnabled(), "arming needs an open session");
    f.select();
    command(Program::Armed, CommandResult::Busy, 181);
    f.step(Event::CONTINUOUS);
    require(f.volumes.dose.teach(Program::Armed, 9, true) == CommandResult::Invalid, "invalid weights remain invalid while busy");
    command(Program::Open, CommandResult::Ok);
    require(f.volumes.dose.teach(Program::Armed, 181, true) == CommandResult::Busy, "a busy machine prevents arming by weight");
    require(f.volumes.scaleEnabled() && session() == Program::Open && !control.required(doseKeys[0], number),
            "opening connects the scale, even on a busy machine, without claiming the dose keys");
    for (uint16_t invalid : {9, 1001})
    {
        command(Program::Armed, CommandResult::Invalid, invalid);
        require(session() == Program::Open, "reject targets outside 1 to 100 g");
    }
    command(Program::Armed, CommandResult::Ok, 170);
    command(Program::Armed, CommandResult::Ok, 181);
    require(session() == Program::Armed && control.required(doseKeys[0], number) && !control.required(Event::CONTINUOUS, number) &&
                !testStorage.count("SCALE"),
            "the latest armed target applies to dose keys only and is never saved");
    reportScale(control, {scale::Link::Ready, 50, millis()});
    f.step(doseKeys[0]);
    require(session() == Program::Running, "the dose key starts the program shot");
    command(Program::Open, CommandResult::Busy);
    command(Program::Armed, CommandResult::Busy, 360);
    f.volumes.queueLearnedTea(300);
    f.save();
    f.handler.applyOutputs(f.actor);
    require(!testStorage.count("T_M") && !f.observed.open(), "tare defers tea writes and water");
    const auto tare = f.tare();
    reportScale(control, {scale::Link::Ready, 0, millis(), tare - 1});
    f.step();
    require(!f.observed.open() && session() == Program::Failed && !f.volumes.scaleEnabled(),
            "an aborted program shot ends the session unsaved and releases the scale");
    f.save();
    require(!testStorage.count("T_M"), "a competing tea result cannot outlive the program owner");
    for (int pulses : {0, 2, 3, 6, 10, 11, 9})
    {
        journal.clear();
        command(Program::Open, CommandResult::Ok);
        command(Program::Armed, CommandResult::Ok, 181);
        reportScale(control, {scale::Link::Ready, 50, millis()});
        f.step(doseKeys[0]);
        f.flow(3);
        const auto id = f.tare();
        f.flow(pulses);
        f.step();
        require(f.observed.open(), "ignore old dose while learning");
        if (pulses == 2)
            reportScale(control, {scale::Link::Ready, 20, millis(), id, 20, 400});
        else if (pulses == 3)
            reportScale(control, {scale::Link::Ready, 20, millis(), id, 20, 181});
        else if (pulses == 10)
            command(Program::Idle, CommandResult::Ok);
        else if (pulses == 11)
        {
            testMillis += 90000;
            reportScale(control, {scale::Link::Ready, 20, millis(), id});
        }
        else
            reportScale(control, {scale::Link::Ready, 181, millis(), id});
        f.step(pulses == 6 ? Event::CONTINUOUS : Event::NONE);
        require(!f.observed.open() && pulseTarget(f.volumes, doseKeys[0]) == 4,
                "stop before committing the new pulse count");
        if (pulses == 0)
        {
            command(Program::Armed, CommandResult::Busy, 360);
            command(Program::Idle, CommandResult::Busy);
            require(session() == Program::Saving, "canceling cannot discard a reached target");
        }
        if (session() == Program::Saving)
        {
            testMillis += 1500;
            reportScale(control, {scale::Link::Ready, 181, millis(), id});
            f.step();
        }
        f.save();
        require(pulseTarget(f.volumes, doseKeys[0]) == (pulses == 9 ? 9u : 4u) &&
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
    reportScale(control, {scale::Link::Scanning, 0, millis()});
    f.step(doseKeys[0]);
    f.flow(8);
    f.step();
    require(f.observed.open(), "regular doseKeys work without the scale after programming");
    f.flow(1);
    f.step();
    require(!f.observed.open(), "learned pulse count stops regular dose");

    // Arm a 36 g program on the first dose key, tare, and return a reporter for this shot.
    const auto startProgram = [&] {
        command(Program::Open, CommandResult::Ok);
        command(Program::Armed, CommandResult::Ok, 360);
        reportScale(control, {scale::Link::Ready, 500, millis()});
        f.step(doseKeys[0]);
        const auto id = f.tare();
        return [&f, &control, id](int weight, unsigned pulses, unsigned ms) {
            testMillis += ms;
            f.flow(pulses);
            reportScale(control, {scale::Link::Ready, weight, millis(), id});
            f.step();
            f.save();
        };
    };
    for (int end : {384, -100, 368})
    {
        const auto report = startProgram();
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
            require(session() == Program::Saving, "and for one second of steady weight");
            report(end, 0, 100);
        }
        // 36.2 - (38.4 - 36.0) = 33.8 g, 40% from 390 to 405 pulses.
        require(session() == (end == 384 ? Program::Saved : Program::Failed) &&
                    pulseTarget(f.volumes, doseKeys[0]) == 396,
                "interpolate this shot only; reject cup removal and missing history");
    }
    for (int end : {440, 460, 461})
    {
        // Close at 36.2 g. A 44 g reading puts us 8 g over target, so look up 28.2 g (312 pulses).
        // At 46 g look up 26.2 g (292 pulses). At 46.1 g even a 9.9 g post-stop gain is too much.
        const auto report = startProgram();
        report(250, 280, 100);
        for (int weight = 251; weight < 360; ++weight)
            report(weight, 1, 100);
        report(362, 5, 100);
        report(end, 0, 600);
        if (end == 461)
        {
            require(session() == Program::Failed && pulseTarget(f.volumes, doseKeys[0]) == 396,
                    "more than 10 g above target keeps the previous dose");
            continue;
        }
        report(end, 0, 1000);
        require(session() == Program::Saved && pulseTarget(f.volumes, doseKeys[0]) == (end == 440 ? 312u : 292u),
                "up to 10 g above target teaches the dose from the longer history");
        f.volumes.dose.setTarget(Preset(doseKeys[0]), DoseMode::Volumetric, 396, false);
    }

    const auto settle = [&](uint32_t &id) {
        command(Program::Open, CommandResult::Ok);
        command(Program::Armed, CommandResult::Ok, 360);
        reportScale(control, {scale::Link::Ready, 500, millis()});
        f.step(doseKeys[0]);
        id = f.tare();
    };
    const auto report = [&](uint32_t id, int weight, unsigned pulses, unsigned ms = 100) {
        testMillis += ms;
        f.flow(pulses);
        reportScale(control, {scale::Link::Ready, weight, millis(), id});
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
            reportScale(control, {scale::Link::Scanning, 0, millis()});
        else
            reportScale(control, {scale::Link::Ready, 364, millis(), failure == 1 ? id + 1 : id});
        f.step();
        f.save();
        require(session() == Program::Failed && pulseTarget(f.volumes, doseKeys[0]) == 396,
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
            reportScale(control, {scale::Link::Ready, 363, millis(), id, 360, 364});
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
        require(session() == Program::Saved && pulseTarget(f.volumes, doseKeys[0]) == (noisy ? 356u : 358u),
                "a jittering or still dripping weight teaches its dose instead of failing");
        f.volumes.dose.setTarget(Preset(doseKeys[0]), DoseMode::Volumetric, 396, false);
    }
    for (bool failWrite : {true, false})
    {
        uint32_t id = 0;
        settle(id);
        report(id, 1, 0);
        // More rising tenths than the history holds; equal readings add no point.
        for (int weight = 100; weight < 220; ++weight)
            report(id, weight, 1);
        report(id, 219, 0);
        report(id, 330, 390);
        report(id, 350, 15);
        report(id, 359, 10);
        report(id, 362, 5);
        f.volumes.queueLearnedDose(presetFor(doseKeys[1]), 5);
        f.save();
        require(session() == Program::Saving, "another dose's save cannot finish a settling program shot");
        report(id, 364, 0, 600);
        report(id, 364, 0, 900);
        require(!f.observed.open() && session() == Program::Saving && !control.begin(1, doseKeys[0], millis(), std::nullopt),
                "no weight shot starts before the learned count is written");
        f.step(Event::CONTINUOUS);
        f.step(doseKeys[1]);
        f.step(Event::AUTO_BACKFLUSH);
        require(!f.observed.open() && control.required(doseKeys[1], number) && !control.required(doseKeys[1], 3 - number),
                "the session's group starts no water before its result is written; other groups may");
        command(Program::Open, CommandResult::Busy);
        require(session() == Program::Saving, "a released program shot keeps its result until it is written");
        testFailWrite = failWrite;
        f.save();
        testFailWrite = false;
        // 36.2 - (36.4 - 36.0) = 35.8 g, 8/9 of the way from 525 to 535 pulses.
        require(session() == (failWrite ? Program::Failed : Program::Saved) &&
                    pulseTarget(f.volumes, doseKeys[0]) == (failWrite ? 396u : 534u),
                "a failed write ends the session unsaved; a small drip interpolates near the stop");
    }

    command(Program::Open, CommandResult::Ok);
    command(Program::Armed, CommandResult::Ok, 181);
    f.step(Event::CONTINUOUS);
    require(f.observed.open() && !control.owns(number), "continuous ignores the armed target");
    f.step(Event::CONTINUOUS_HELD);
    require(!f.observed.open() && f.state.programming.keypad() == ProgrammingTarget::NONE && session() == Program::Armed,
            "holding continuous cannot take an armed scale session");
    command(Program::Idle, CommandResult::Ok);
    require(session() == Program::Idle && !f.volumes.scaleEnabled(), "canceling an armed session releases the scale");
    reportScale(control, {scale::Link::Ready, 50, millis()});
    require(!control.begin(number, doseKeys[0], millis(), std::nullopt),
            "a left-over ready sample cannot start a scale shot after cancellation");
    command(Program::Idle, CommandResult::Ok);
    require(session() == Program::Idle, "canceling twice is harmless");
    journal.clear();
    for (bool armed : {false, true})
    {
        command(Program::Open, CommandResult::Ok);
        if (armed) command(Program::Armed, CommandResult::Ok, 181);
        testMillis += scale::sessionTimeoutMs - 1;
        reportScale(control, {scale::Link::Scanning, 0, millis()});
        require(session() == (armed ? Program::Armed : Program::Open), "the session lasts two minutes");
        testMillis += 1;
        reportScale(control, {scale::Link::Scanning, 0, millis()});
        require(session() == Program::Failed && !f.volumes.scaleEnabled(), "an unused session times out");
    }
    require(!journal.entries().size, "routine expiry of an open or armed program is not an error");

    f.select();
    f.step(Event::CONTINUOUS);
    require(f.state.programming.keypad() == ProgrammingTarget::NONE, "keypad programming works again after expiry");

    // In Brew by Weight, learning a pulse target would silently create an inactive dose.
    f.enableWeight(brew);
    command(Program::Open, CommandResult::Ok);
    command(Program::Armed, CommandResult::Invalid, 181);
    command(Program::Idle, CommandResult::Ok);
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
        require(volumes.dose.setMode(DoseMode::Timed, false) == CommandResult::Ok &&
                    volumes.dose.setTargets(DoseMode::Timed, {123, 97, 0, 456}) == CommandResult::Ok &&
                    volumes.dose.setName(Preset::LeftDouble, "House", false) == CommandResult::Ok,
                "seed a distinct Timed dose and its siblings");
        previous = volumes.dose.settings();
        persisted = testBlobs.at(doseKey);
        testMillis = UINT32_MAX - 8000;
        volumes.dose.teach(scale::Program::Open, 0, false);
        require(session() == Program::Open, "Timed accepts the existing Program by Weight open command");
        volumes.dose.teach(scale::Program::Armed, 360, false);
        require(session() == Program::Armed && volumes.dose.settings().mode == DoseMode::Timed, "Timed arms with actual mode readback");
        reportScale(control, {scale::Link::Ready, 500, millis()});
        step(dose);
        tareId = tare();
    }

    Program session() const { return volumes.scale.teachingState(); }

    void report(int weight, uint32_t elapsed, Event key = Event::NONE)
    {
        testMillis += elapsed;
        reportScale(control, {scale::Link::Ready, weight, millis(), tareId});
        step(key);
    }

    void expectReboot(const DoseSettings &expected)
    {
        MachineSettings reboot(preferences);
        reboot.setup();
        require(reboot.dose.ready() && reboot.dose.settings().sameEditable(expected), "reboot restores the complete Timed snapshot");
    }

    void expectPreset(uint32_t duration)
    {
        reportScale(control, {scale::Link::Off, 0, millis()});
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
        reportScale(f.control, {scale::Link::Ready, 360, millis(), f.tareId});
        f.group.handleState(f.group.sample(), millis());
        testMillis += 7; // The valve's applied closure, not the decision time, ends learning.
        f.applyValve();
        return 15069;
    }
    if (scenario == TimedCase::PourLoss)
    {
        testMillis += 500;
        reportScale(f.control, {scale::Link::Scanning, 0, millis()});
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
        reportScale(f.control, recovered);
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
        f.report(scenario == TimedCase::InvalidWeight ? 461 : 361, 1500); // 46.1 g is 10.1 g above target.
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
        require(!f.observed.open() && f.volumes.dose.settings().sameEditable(f.previous) && testBlobs.at(f.doseKey) == f.persisted,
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
                    f.volumes.dose.settings().sameEditable(expected) && !pulseTarget(f.volumes, f.dose),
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
            require(f.volumes.dose.teach(scale::Program::Idle, 0, false) == CommandResult::Ok, "app cancel is accepted during the pour");
        }
        f.report(360, 7, stopKey ? Event::CONTINUOUS : Event::NONE);
        require(!f.observed.open() && f.session() == Program::Failed && !f.state.programming.busy(),
                "STOP or cancel takes precedence over a target arriving on that pass");
        f.report(361, 1500);
        f.save();
        require(f.volumes.dose.settings().sameEditable(f.previous) && testBlobs.at(f.doseKey) == f.persisted,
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
                    f.volumes.dose.settings().sameEditable(f.previous) && testStoredDose(unsigned(f.dose)) == expected.targets[unsigned(f.dose)],
                "the durable outcome is independent of the failed acknowledgement and live readback stays unchanged");
        f.step(f.dose, 4999);
        f.save();
        require(!f.observed.open() && !f.volumes.dose.ready(), "presets stay blocked before the idle reload deadline");
        f.step(Event::NONE, 1);
        f.save();
        require(f.volumes.dose.ready() && f.volumes.dose.settings().sameEditable(expected) && f.session() == Program::Failed,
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
    const auto session = [&] { return m.volumes.scale.teachingState(); };
    m.volumes.dose.setTarget(Preset(doseKeys[0]), DoseMode::Volumetric, 4, false);
    m.volumes.dose.setTarget(Preset(doseKeys[1]), DoseMode::Volumetric, 3, false);
    m.volumes.dose.teach(scale::Program::Open, 0, false);
    m.volumes.dose.teach(scale::Program::Armed, 181, false);
    m.tick(Event::NONE, Event::CONTINUOUS);
    require(m.state.groupTwo.open(), "group two pours continuously");

    reportScale(control, {scale::Link::Ready, 50, millis()});
    m.tick(doseKeys[0]);
    const auto tare = control.forGroup(1).tareRequest();
    const auto weigh = [&](int tenths, unsigned ms, Event one = Event::NONE) {
        testMillis += ms;
        reportScale(control, {scale::Link::Ready, tenths, millis(), tare});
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
    require(session() == Program::Saving && control.owns(1) && m.volumes.scale.activity(m.volumes.scaleEnabled()).groups[0].phase == scale::Phase::Settling,
            "STOP cannot discard the closing weight");
    require(m.volumes.scaleEnabled() && m.volumes.scale.activity(m.volumes.scaleEnabled()).groups[0].link == scale::Link::Ready,
            "the scale stays connected while the closing weight settles");
    weigh(181, 1500);
    require(!m.state.groupOne.open() && m.state.groupTwo.open() && session() == Program::Saving &&
                pulseTarget(m.volumes, doseKeys[0]) == 4,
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
                pulseTarget(m.volumes, doseKeys[0]) == 9,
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
            require(f.volumes.dose.setTarget(Preset(dose), DoseMode::Volumetric, 7, false) == CommandResult::Ok, "seed dose");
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
            require(!f.observed.open() && pulseTarget(f.volumes, dose) == 7,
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
        require(f.volumes.dose.setTarget(Preset(doseKeys[0]), DoseMode::Volumetric, 3, false) == CommandResult::Ok, "seed other-owner dose");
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
            require(pulseTarget(f.volumes, dose) == 11,
                    "learning saves only pulses since the selected dose began");
            PreferenceHelper rebootPreferences;
            MachineSettings reboot{rebootPreferences};
            reboot.setup();
            require(pulseTarget(reboot, dose) == 11, "learned dose survives reload");
            for (Event untouched : doseKeys)
                if (untouched != dose)
                    require(pulseTarget(reboot, untouched) == 0, "save changes only selected dose");

            f.select();
            f.step(dose);
            f.flow(14);
            f.step();
            require(f.observed.open(), "learning outlasts the previously saved target");
            f.group.stop();
            require(!f.observed.open() && f.state.programming.keypad() == ProgrammingTarget::NONE &&
                        pulseTarget(f.volumes, dose) == 11,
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
                            pulseTarget(f.volumes, dose) == 11,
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

    require(f.volumes.dose.setTarget(Preset(doseKeys[0]), DoseMode::Volumetric, 2, false) == CommandResult::Ok, "seed a two-pulse dose");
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
            require(f.volumes.dose.setTarget(Preset(dose), DoseMode::Volumetric, 2, false) == CommandResult::Ok, "seed two-pulse dose");
            f.flow(1); // Immediately before start: excluded by the start snapshot.
            f.step(dose);
            f.flow(1); // Immediately after start: included without a clock tick.
            f.step();
            require(f.observed.open(), "pre-start pulse excluded; post-start pulse below target");
            f.flow(1);
            f.step(Event::CONTINUOUS);
            require(!f.observed.open() && pulseTarget(f.volumes, dose) == 2,
                    "last pulse with normal STOP stops without changing the dose");

            require(f.volumes.dose.setTarget(Preset(dose), DoseMode::Volumetric, 5, false) == CommandResult::Ok, "seed distinct prior learning dose");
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
                        pulseTarget(f.volumes, dose) == 2,
                    "learning save includes final pulse and excludes pre-start pulse");
            PreferenceHelper rebootPreferences;
            MachineSettings reboot{rebootPreferences};
            reboot.setup();
            require(pulseTarget(reboot, dose) == 2, "boundary dose survives reload");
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
        require(f.volumes.dose.setTarget(Preset(doseKeys[0]), DoseMode::Volumetric, 77, false) == CommandResult::Ok, "seed previous dose");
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
        require(pulseTarget(f.volumes, doseKeys[0]) == 4 && shot.outcome == uint8_t(shots::Outcome::Stopped),
                "learning STOP saves the count regardless of a prior gap");
    }
}

void weightedLearningGap(int number)
{
    {
        journal.clear();
        GroupFixture f(number);
        require(f.volumes.dose.setTarget(Preset(doseKeys[0]), DoseMode::Volumetric, 80, false) == CommandResult::Ok, "seed previous dose");
        auto &control = f.volumes.scale;
        f.volumes.dose.teach(scale::Program::Open, 0, false);
        f.volumes.dose.teach(scale::Program::Armed, 360, false);
        reportScale(control, {scale::Link::Ready, 50, millis()});
        f.step(doseKeys[0]);
        const auto tare = f.tare();
        f.flow(100);
        reportScale(control, {scale::Link::Ready, 359, ++testMillis, tare});
        f.step();
        f.flow(10);
        reportScale(control, {scale::Link::Ready, 358, ++testMillis, tare, 358, 360});
        f.step();
        require(!f.observed.open(), "a peak in a batch must cut water");
        for (int i = 0; i < 2; ++i)
        {
            testMillis += 750;
            reportScale(control, {scale::Link::Ready, 360, millis(), tare});
            f.step();
        }
        f.save();
        require(f.volumes.scale.teachingState() == scale::Program::Saved &&
                    pulseTarget(f.volumes, doseKeys[0]) == 110,
                "a batch peak at the target teaches the pulses of that pass");
        require(!journal.entries().size, "an accepted batch peak never reports a scale failure");
    }
    for (uint32_t cutoff : {18000u, 15000u, 14999u, 10000u})
    {
        GroupFixture f(number);
        f.history.load(f.preferences);
        require(f.volumes.dose.setTarget(Preset(doseKeys[0]), DoseMode::Volumetric, 80, false) == CommandResult::Ok, "seed previous weighted dose");
        auto &control = f.volumes.scale;
        f.volumes.dose.teach(scale::Program::Open, 0, false);
        f.volumes.dose.teach(scale::Program::Armed, 360, false);
        reportScale(control, {scale::Link::Ready, 50, millis()});
        f.step(doseKeys[0]);
        const auto tare = f.tare();
        const auto opened = testMillis;
        f.flow(1);
        const auto report = [&](int weight) {
            reportScale(control, {scale::Link::Ready, weight, millis(), tare});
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
                    f.volumes.scale.teachingState() == (valid ? scale::Program::Saved : scale::Program::Failed) &&
                    pulseTarget(f.volumes, doseKeys[0]) == (valid ? 2u : 80u) &&
                    shot.outcome == uint8_t(valid ? shots::Outcome::Target : shots::Outcome::Aborted),
                "teaching still needs two edges; a gap alone cannot invalidate a dose");
    }
}

void appliedFlowWindow(int number)
{
    for (unsigned delay : {0u, 1u, 2u})
    {
        StateMachineFixture m;
        m.volumes.dose.setTarget(Preset(doseKeys[0]), DoseMode::Volumetric, 80, false);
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
        require(!m.state.programming.busy() && pulseTarget(m.volumes, doseKeys[0]) == 10,
                "learn only pulses inside the applied frame, even when closing after a gap");
    }
}

void timedCutoffWithOldFlowSample(int number)
{
    GroupFixture f(number);
    constexpr uint32_t duration = 7123;
    require(f.volumes.dose.setMode(DoseMode::Timed, false) == CommandResult::Ok, "select Timed");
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
            split.volumes.dose.setTarget(Preset(doseKeys[0]), DoseMode::Volumetric, 3, false);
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
            require(burst.volumes.dose.setTarget(Preset(doseKeys[0]), DoseMode::Volumetric, 100, false) == CommandResult::Ok, "seed burst dose");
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
        require(f.volumes.dose.setTarget(Preset(doseKeys[0]), DoseMode::Volumetric, 100, false) == CommandResult::Ok, "seed a dose");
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
        require(pulseTarget(f.volumes, doseKeys[0]) == 100, "a stopped dose keeps its setting");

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
        require(pulseTarget(f.volumes, doseKeys[1]) == 2 && testStoredDose(1) == 2,
                "STOP saves the learned dose after the warning");

        // Flow that keeps arriving is never cut off, however long the shot runs.
        for (bool learning : {false, true})
        {
            require(f.volumes.dose.setTarget(Preset(doseKeys[0]), DoseMode::Volumetric, 7, false) == CommandResult::Ok, "seed safety dose");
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
            require(pulseTarget(f.volumes, doseKeys[0]) == (learning ? 120 : 7),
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
                    pulseTarget(f.volumes, doseKeys[0]) == 2,
                "manual stop saves the learned dose after stalled flow");

        // A weight dose stops at its weight, never for missing pulses.
        auto &control = f.volumes.scale;
        f.enableWeight(brew);
        reportScale(control, {scale::Link::Ready, 50, millis()});
        f.step(doseKeys[3]);
        const auto tare = f.tare();
        for (uint32_t elapsed = 0; elapsed <= noPulseLimit + 5000; elapsed += 500)
        {
            testMillis += 500;
            reportScale(control, {scale::Link::Ready, 100, millis(), tare});
            f.step();
        }
        require(f.observed.open() && control.owns(number) && !f.group.snapshot().noFlow,
                "a normal weight dose runs without a flow-meter warning");
        f.step(Event::CONTINUOUS);
        require(f.volumes.dose.setMode(DoseMode::Volumetric, false) == CommandResult::Ok, "confirm volumetric mode");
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
    const auto state = [&] { return control.calibrationState(); };
    const auto perLitre = [&] { return v.scale.activity(v.scaleEnabled()).pulsesPerLitre[number - 1]; };
    const auto send = [&](uint8_t command) { return control.calibrate(command, number); };
    require(send(0) == CommandResult::Ok && state() == Calibration::Idle, "canceling without a session is harmless");
    require(!f.volumes.scaleEnabled() && !control.required(Event::CONTINUOUS, number), "volumetric mode leaves the scale off");
    require(send(1) == CommandResult::Ok && state() == Calibration::Armed && control.calibrationTarget() == number && f.volumes.scaleEnabled() &&
                control.required(Event::CONTINUOUS, number) && !control.required(doseKeys[0], number) &&
                !control.required(Event::CONTINUOUS, other),
            "arming connects the scale and claims only this group's Continuous key");
    require(f.volumes.dose.teach(scale::Program::Open, 0, false) == CommandResult::Busy, "a program-by-weight session waits for calibration");
    require(f.volumes.dose.teach(scale::Program::Armed, 9, false) == CommandResult::Invalid, "an invalid weight remains invalid during calibration");
    require(f.volumes.dose.teach(scale::Program::Armed, 181, false) == CommandResult::Busy && state() == Calibration::Armed && control.calibrationTarget() == number,
            "a valid program target reports busy without changing calibration");
    journal.clear();
    testMillis += scale::sessionTimeoutMs - 1;
    reportScale(control, {scale::Link::Scanning, 0, millis()});
    require(state() == Calibration::Armed, "an armed calibration lasts two minutes");
    testMillis += 1;
    reportScale(control, {scale::Link::Scanning, 0, millis()});
    require(state() == Calibration::Failed && !f.volumes.scaleEnabled(), "an unused calibration times out");
    require(!journal.entries().size, "routine calibration expiry is not an error");
    f.volumes.dose.teach(scale::Program::Open, 0, false);
    require(send(1) == CommandResult::Busy, "calibration waits for a program-by-weight session");
    testMillis += scale::sessionTimeoutMs;
    reportScale(control, {scale::Link::Scanning, 0, millis()});
    require(send(1) == CommandResult::Ok, "an ended program session no longer blocks calibration");
    reportScale(control, {scale::Link::Ready, 50, millis()});
    require(!control.begin(other, Event::CONTINUOUS, millis(), std::nullopt), "only the armed group can claim the scale with Continuous");
    require(state() == Calibration::Armed, "another group's shot keeps the calibration armed");
    require(f.volumes.dose.setMode(DoseMode::BrewByWeight, false) == CommandResult::Busy && state() == Calibration::Armed,
            "an armed calibration blocks a mode change");
    require(send(0) == CommandResult::Ok && state() == Calibration::Idle, "cancel disarms");

    require(send(1) == CommandResult::Ok, "arm before the first reading");
    scale::Sample lost{scale::Link::Scanning, 0, millis()};
    lost.interrupted = true;
    reportScale(control, lost);
    require(state() == Calibration::Failed, "a first reading followed by loss within one poll disarms calibration");
    expectDiagnostic(Code::ScaleSessionFailed, number, 2);
    for (auto loss : {scale::Link::Scanning, scale::Link::Stale, scale::Link::Ready})
    {
        reportScale(control, {scale::Link::Off, 0, millis()});
        require(send(1) == CommandResult::Ok, "a new calibration can wait for discovery");
        reportScale(control, {scale::Link::Scanning, 0, millis()});
        reportScale(control, {scale::Link::Connecting, 0, millis()});
        reportScale(control, {scale::Link::Ready, 50, millis()});
        require(state() == Calibration::Armed, "initial connection keeps calibration armed");
        const auto at = millis();
        if (loss == scale::Link::Ready) testMillis += scale::staleAfterMs;
        reportScale(control, {loss, 50, at});
        require(state() == Calibration::Failed && !f.state.programming.busy(),
                "losing a ready scale disarms calibration and releases programming");
        reportScale(control, {scale::Link::Ready, 50, millis()});
        require(state() == Calibration::Failed && !control.required(Event::CONTINUOUS, number),
                "reconnecting cannot reclaim Continuous without a new arm");
    }
    require(f.volumes.dose.setMode(DoseMode::BrewByWeight, false) == CommandResult::Ok &&
                f.volumes.dose.setTarget(Preset(0), DoseMode::BrewByWeight, 190, false) == CommandResult::Ok, "configure one weight dose for the calibration scenario");
    require(send(1) == CommandResult::Ok, "calibration can arm with an already connected scale");
    f.step(doseKeys[1]);
    require(!control.forGroup(number).tareRequest() && state() == Calibration::Armed, "an unset weight dose cannot start or cancel calibration");
    require(control.begin(number, doseKeys[0], millis(), ScaleControl::WeightDose{360, 0}) && !control.forGroup(number).calibrating(),
            "a dose key does not start the armed calibration");
    control.release(number);
    reportScale(control, interruptedReading(50));
    require(state() == Calibration::Failed, "a fast reconnect between polls cannot resume calibration");
    require(f.volumes.dose.setMode(DoseMode::Volumetric, false) == CommandResult::Ok, "confirm volumetric mode");

    uint32_t tare = 0;
    const auto weigh = [&](int tenths, unsigned ms = 100, Event event = Event::NONE) {
        testMillis += ms;
        reportScale(control, {scale::Link::Ready, tenths, millis(), tare});
        f.step(event);
    };
    const auto start = [&] {
        send(1);
        reportScale(control, {scale::Link::Ready, 50, millis()});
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
    require(v.tea.setDuration(3100, false) == CommandResult::Ok, "confirm tea before calibration recovery");
    start();
    require(send(1) == CommandResult::Busy, "a running calibration cannot be armed again");
    f.flow(399);
    weigh(1999);
    require(f.observed.open(), "keep filling the bowl below 200 g");
    f.flow(1);
    weigh(2003);
    require(!f.observed.open() && state() == Calibration::Settling, "close at 200 g and wait for the drip");
    require(send(0) == CommandResult::Busy && state() == Calibration::Settling, "cancel cannot discard a full bowl");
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
    require(perLitre() == 1990 && v.scale.activity(v.scaleEnabled()).pulsesPerLitre[other - 1] == 1777 && journal.entries().size == 0,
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
        reportScale(m.volumes.scale, {scale::Link::Ready, 2000, millis(), token});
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
        reportScale(control, {scale::Link::Ready, tenths, millis(), tare});
        m.tick(Event::NONE, Event::NONE, false, 0);
    };
    const auto start = [&] {
        reportScale(control, {scale::Link::Ready, 1200, millis(), tare});
        m.tick(doseKeys[2]);
        const auto activity = m.volumes.scale.activity(m.volumes.scaleEnabled());
        require(activity.groups[0].phase == scale::Phase::Taring, "report group one taring before water flows");
        tare = control.forGroup(1).tareRequest();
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
    reportScale(control, {scale::Link::Ready, 1200, millis(), tare});
    m.tick(doseKeys[2]);
    m.tick(Event::NONE, Event::NONE, false, 3000);
    require(!control.owns(1) && !m.state.groupOne.open() && newest() == 3, "a failed tare is not a shot");
    require(m.volumes.dose.setMode(DoseMode::Volumetric, false) == CommandResult::Ok, "confirm volumetric mode");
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
        const auto select = [&](DoseMode mode, bool busy = false) {
            return f.volumes.dose.setMode(mode, busy);
        };
        const auto rename = [&](unsigned i, std::string_view name, bool busy = false) {
            return f.volumes.dose.setName(Preset(i), name, busy);
        };
        const auto doses = [&]() -> const DoseSettings & { return f.volumes.dose.settings(); };
        const std::string fullName(32, 'Z');
        require(rename(0, "") == CommandResult::Ok && rename(1, fullName) == CommandResult::Ok && rename(2, "Old") == CommandResult::Ok, "save names independently");
        require(rename(4, "Invalid") == CommandResult::Invalid && rename(1, fullName + 'Z') == CommandResult::Invalid && rename(1, {"a\0b", 3}) == CommandResult::Invalid,
                "reject names that do not fit their slots");
        require(rename(1, "Busy", true) == CommandResult::Busy && select(DoseMode(99)) == CommandResult::Invalid, "reject edits while busy and unknown modes");
        f.volumes.dose.teach(scale::Program::Open, 0, false);
        require(rename(1, "Reserved") == CommandResult::Busy, "an open program reserves settings");
        f.volumes.dose.teach(scale::Program::Idle, 0, false);
        require(f.volumes.dose.setTarget(Preset(2), DoseMode::Volumetric, 19, false) == CommandResult::Ok, "program a pulse dose");
        f.step(doseKeys[2]);
        require(f.observed.open() && select(DoseMode::BrewByWeight, f.state.settingsBlockedByOperation()) == CommandResult::Busy,
                "a running extraction blocks a confirmed mode change");
        f.flow(19);
        f.step();
        require(!f.observed.open(), "the open shot retains its original target");
        require(select(DoseMode::Volumetric) == CommandResult::Ok && doses().targets[2] == 19,
                "reselecting preserves the existing dose");
        require(select(DoseMode::BrewByWeight) == CommandResult::Ok && doses().targets == DoseValues{}, "a confirmed change leaves all targets unset");
        journal.clear();
        reportScale(control, {scale::Link::Ready, 0, millis()});
        f.step(doseKeys[2]);
        require(!f.observed.open() && !control.forGroup(number).tareRequest() && journal.entries().size == 0 &&
                    Serial.lastLine.find("dose 3 is unset") != std::string::npos,
                "an unset weight dose reports a transient notice without requesting tare");
        require(f.volumes.dose.setTarget(Preset(2), DoseMode::BrewByWeight, 9, false) == CommandResult::Invalid && f.volumes.dose.setTarget(Preset(2), DoseMode::BrewByWeight, 1001, false) == CommandResult::Invalid &&
                    f.volumes.dose.setTarget(Preset(2), DoseMode::BrewByWeight, 240, false) == CommandResult::Ok, "validate the active weight target");
        auto start = [&] {
            reportScale(control, {scale::Link::Ready, 50, millis()});
            f.step(doseKeys[2]);
            return f.tare();
        };
        auto weigh = [&](int weight, uint32_t id, unsigned ms) {
            testMillis += ms;
            reportScale(control, {scale::Link::Ready, weight, millis(), id});
            f.step();
        };
        auto tare = start();
        require(select(DoseMode::Volumetric) == CommandResult::Busy && rename(2, "Busy") == CommandResult::Busy, "a scale owner blocks a confirmed change");
        require(f.volumes.dose.repair({}, false) == CommandResult::Busy, "a scale owner also blocks confirmed repair");
        require(f.volumes.dose.setTarget(Preset(2), DoseMode::BrewByWeight, 250, false) == CommandResult::Busy, "an active shot keeps its weight target");
        weigh(240, tare, 50);
        weigh(252, tare, 600);
        weigh(252, tare, 900);
        require(rename(2, "House") == CommandResult::Ok, "renaming does not reset the learned correction");
        decltype(DoseSettings::names) names{};
        names[1].fill('Z');
        names[2] = {'H', 'o', 'u', 's', 'e'};
        const auto before = testBlobWrites;
        require(select(DoseMode::BrewByWeight) == CommandResult::Ok && testBlobWrites == before,
                "same-mode selection writes nothing");
        tare = start();
        weigh(228, tare, 50);
        require(!f.observed.open() && control.forGroup(number).lastShotCorrection() == 12, "cancel and same-mode selection preserve learned correction");
        const auto counters = f.handler.usageCounters().values().groups;
        require(counters[number - 1][size_t(usage::Group::Extractions)] == 3, "count the three completed extractions");
        require(select(DoseMode::Volumetric) == CommandResult::Ok && doses().targets == DoseValues{} && select(DoseMode::BrewByWeight) == CommandResult::Ok && doses().targets == DoseValues{},
                "neither mode restores the old targets on return");
        require(doses().names == names && f.handler.usageCounters().values().groups == counters,
                "names and usage survive the mode changes");
        require(f.volumes.dose.setTarget(Preset(2), DoseMode::BrewByWeight, 240, false) == CommandResult::Ok, "reprogram the same weight");
        tare = start();
        weigh(235, tare, 50);
        require(f.observed.open(), "the old correction cannot cut off the reprogrammed dose early");
        weigh(240, tare, 50);
        require(!f.observed.open() && control.forGroup(number).lastShotCorrection() == 0, "the corrected cutoff starts over");

        MachineSettings reboot{f.preferences};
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
        both.volumes.dose.setTarget(Preset(doseKeys[0]), DoseMode::Volumetric, 7, false);
        both.volumes.dose.teach(scale::Program::Open, 0, false);
        both.volumes.dose.teach(scale::Program::Armed, 181, false);
        reportScale(scale, {scale::Link::Ready, 50, millis()});
        both.tick(doseKeys[0], doseKeys[0]);
        require(scale.owns(1) && !both.state.groupValveOpen() && both.state.groupTwo.button() == Event::NONE,
                "simultaneous armed doses must not turn the second key into a volumetric pour");
    }
    StateMachineFixture m;
    m.history.load(m.preferences);
    auto &control = m.volumes.scale;
    auto &v = m.volumes;
    v.dose.setTarget(Preset(doseKeys[0]), DoseMode::Volumetric, 7, false);
    uint32_t tare = 0;
    const auto weigh = [&](int tenths, unsigned ms, Event one = Event::NONE) {
        testMillis += ms;
        reportScale(control, {scale::Link::Ready, tenths, millis(), tare});
        m.tick(one, Event::NONE, false, 0);
    };
    // Starts the armed weight shot on group two, then a 6.1 s dose of seven pulses on group one.
    const auto pourBoth = [&](Event two) {
        reportScale(control, {scale::Link::Ready, 50, millis()});
        m.tick(Event::NONE, two);
        tare = control.forGroup(2).tareRequest();
        weigh(0, 0);
        weigh(0, 100);
        weigh(1, 50);
        require(m.state.groupTwo.open() && control.owns(2), "group two pours by weight");
        weigh(20, 100, doseKeys[0]);
        const auto activity = m.volumes.scale.activity(m.volumes.scaleEnabled());
        require(activity.groups[0].phase == scale::Phase::Idle && activity.groups[1].phase == scale::Phase::Running, "only group two owns the weight during concurrent pours");
        for (int i = 0; i < 6; ++i)
            weigh(20, 1000);
        m.pulses(1, 7);
        weigh(20, 100);
        require(!m.state.groupOne.open() && m.state.groupTwo.open(), "group one reaches its dose first");
        const auto &log = m.history.entries();
        return log.records[shots::newest(log) % shots::capacity];
    };

    m.volumes.dose.teach(scale::Program::Open, 0, false);
    m.volumes.dose.teach(scale::Program::Armed, 181, false);
    auto shot = pourBoth(doseKeys[1]);
    require(m.volumes.scale.teachingState() == scale::Program::Running && shot.seq == 1 && shot.group == 1 &&
                shot.flags == 0 && shot.targetPulses == 7 && shot.outcome == uint8_t(shots::Outcome::Target),
            "a program shot on group two leaves group one's dose an ordinary shot with its target");
    m.tick(Event::NONE, Event::CONTINUOUS);

    require(control.calibrate(1, 2) == CommandResult::Ok, "arm the calibration of group two");
    shot = pourBoth(Event::CONTINUOUS);
    require(control.forGroup(2).calibrating() && shot.group == 1 && shot.flags == 0 && shot.targetPulses == 7 && shot.seq == 3,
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
        reportScale(scale, {scale::Link::Ready, 50, millis()});
        buttons(Event::NONE, doseKeys[0]);
        const auto request = scale.forGroup(weighed).tareRequest();
        for (uint32_t delay : {0u, 100u})
        {
            testMillis += delay;
            reportScale(scale, {scale::Link::Ready, 0, millis(), request});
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
        reportScale(scale, {scale::Link::Scanning, 0, millis()});
        buttons(Event::NONE, Event::NONE);
        require(scale.owns(weighed) && testPins[manualValve] && testPins[weighedValve] && testPins[pins::RELAY_PUMP],
                "a lost scale leaves both open valves and the shared pump running, and keeps its owner");
        buttons(Event::NONE, Event::CONTINUOUS);
        require(!scale.anyActive() && !testPins[weighedValve] && testPins[manualValve] && testPins[pins::RELAY_PUMP],
                "STOP closes only the weighed valve while the manual group needs the pump");
        buttons(Event::CONTINUOUS, Event::NONE);
        require(!testPins[manualValve] && !testPins[pins::RELAY_PUMP], "only the manual Stop ends its pump demand");
    }
}
