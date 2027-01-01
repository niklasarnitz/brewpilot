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
        if (valveOpen && !wasOpen)
            group.valveOpened(group.meter.sample());
        else if (valveOpen || wasOpen)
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
    const auto arm = [&](CommandResult result, uint16_t weight) {
        require(f.volumes.dose.arm(weight, false) == result, "arm result");
    };
    const auto cancel = [&](CommandResult result) { require(control.cancel() == result, "cancel result"); };
    f.volumes.dose.setTarget(Preset(doseKeys[0]), DoseMode::Volumetric, 4, false);
    require(f.volumes.dose.arm(9, true) == CommandResult::Invalid, "invalid weights remain invalid while busy");
    require(f.volumes.dose.arm(181, true) == CommandResult::Busy, "a busy machine prevents arming by weight");
    for (uint16_t invalid : {9, 1001})
    {
        arm(CommandResult::Invalid, invalid);
        require(session() == Program::Idle, "reject targets outside 1 to 100 g");
    }
    require(!f.volumes.scaleEnabled(), "a refused arm connects no scale");
    arm(CommandResult::Ok, 170);
    arm(CommandResult::Ok, 181);
    require(session() == Program::Armed && control.startsArmedSession(doseKeys[0]) && !control.startsArmedSession(Event::CONTINUOUS) &&
                !testStorage.count("SCALE"),
            "the latest armed target applies to dose keys only and is never saved");
    reportScale(control, {scale::Link::Ready, 50, millis()});
    f.step(doseKeys[0]);
    require(session() == Program::Running, "the dose key starts the program shot");
    arm(CommandResult::Busy, 360);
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
        arm(CommandResult::Ok, 181);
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
            cancel(CommandResult::Ok);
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
            arm(CommandResult::Busy, 360);
            cancel(CommandResult::Busy);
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
        arm(CommandResult::Ok, 360);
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
    const auto weighed = [&] { return f.volumes.dose.settings().weighed[0]; };
    struct Settled { int end; uint32_t pulses; };
    // The valve closes at 34.2 g, 5 % early. From 200 to 365 pulses the cup gains 16.4 g, so every
    // tenth it ends beside 36.0 g moves the dose by 165/164 pulses.
    for (const auto [end, pulses] : {Settled{384, 341}, {350, 375}, {460, 264}, {360, 365}, {-100, 365}, {461, 365}})
    {
        const auto report = startProgram();
        report(200, 150, 100); // A knock past the middle does not start the second half.
        report(100, 0, 100);
        report(180, 50, 100);
        report(330, 150, 100);
        report(341, 10, 100);
        require(f.observed.open(), "the program pours up to 0.1 g below its early cutoff");
        report(344, 5, 100);
        require(!f.observed.open() && session() == Program::Saving,
                "shut off early and keep weighing without saving the raw count");
        report(end, 7, 600);
        const bool saved = end != -100 && end != 461; // More than 10 g above target is no drip.
        if (saved)
        {
            report(end, 0, 899);
            require(session() == Program::Saving, "wait at least 1.5 seconds after closure");
            report(end, 0, 1);
            require(session() == Program::Saving, "and for one second of steady weight");
            report(end, 0, 100);
        }
        require(session() == (saved ? Program::Saved : Program::Failed) &&
                    pulseTarget(f.volumes, doseKeys[0]) == pulses && weighed() == WeighedDose{pulses, 360, 99394},
                "correct over- and undershoot by the flow of the second half; a failed shot keeps the dose and its weight");
    }
    {
        const auto report = startProgram();
        report(100, 110, 100);
        report(300, 90, 100); // A knock just before the middle. The next true weight is past it.
        report(190, 10, 100);
        report(330, 140, 100);
        report(344, 14, 100);
        report(384, 0, 600);
        report(384, 0, 1000);
        // From 19.0 g on every pulse adds 0.1 g. 2.4 g over target: 24 of 364 pulses less.
        require(session() == Program::Saved && weighed() == WeighedDose{340, 360, 100000},
                "a knock at the middle does not distort the flow of the second half");
    }
    {
        const auto report = startProgram();
        report(150, 200, 100);
        report(350, 200, 100);
        report(368, 0, 600);
        report(368, 0, 1000);
        // 400 pulses for 35.0 g, 0.8 g over target: 9.14 pulses less.
        require(session() == Program::Saved && weighed() == WeighedDose{391, 360, 87500},
                "without a reading in the second half the whole shot gives the flow");
        f.volumes.dose.setTarget(Preset(doseKeys[0]), DoseMode::Volumetric, 396, false);
    }

    const auto settle = [&](uint32_t &id) {
        arm(CommandResult::Ok, 360);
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
        report(id, 180, 10);
        report(id, 344, failure == 2 ? 0 : 5);
        testMillis += failure == 2 ? 5000 : 600;
        if (failure == 0)
            reportScale(control, {scale::Link::Scanning, 0, millis()});
        else
            reportScale(control, {scale::Link::Ready, 364, millis(), failure == 1 ? id + 1 : id});
        f.step();
        f.save();
        require(session() == Program::Failed && pulseTarget(f.volumes, doseKeys[0]) == 396,
                "a lost scale, a new tare or a second half without pulses discard the program shot");
        expectDiagnostic(Code::ScaleAborted, number,
                         int32_t(failure == 2 ? ScaleAbort::NoLearnableFlow : ScaleAbort::InvalidSettlement));
    }
    // Drips and scale noise: ±0.2 g still settles, and after 5 s the latest weight stands.
    for (bool noisy : {false, true})
    {
        uint32_t id = 0;
        settle(id);
        report(id, 1, 0);
        report(id, 180, 180);
        report(id, 341, 161);
        report(id, 344, 3);
        require(session() == Program::Saving, "the program shot closes before its target");
        const int high = noisy ? 366 : 364;
        for (int i = 0; i < 6 && control.owns(number); ++i)
        {
            report(id, i % 2 ? high : 363, 0, noisy ? 900 : 400);
            require(noisy || i < 3 || !control.owns(number), "a weight within 0.2 g settles");
            require(!noisy || i == 5 || control.owns(number), "a moving weight waits up to 5 s");
        }
        f.save();
        // 344 pulses at 0.1 g each. Settled at 36.4 g: 4 fewer. After 5 s at 36.6 g: 6 fewer.
        require(session() == Program::Saved && pulseTarget(f.volumes, doseKeys[0]) == (noisy ? 338u : 340u),
                "a jittering or still dripping weight teaches its dose instead of failing");
        f.volumes.dose.setTarget(Preset(doseKeys[0]), DoseMode::Volumetric, 396, false);
    }
    {
        uint32_t id = 0;
        settle(id);
        report(id, 180, 180);
        report(id, 344, 164);
        report(id, 363, 0, 600);
        testMillis += 600;
        reportScale(control, {scale::Link::Ready, 363, millis(), id, 360, 364});
        f.step();
        report(id, 363, 0, 600);
        require(session() == Program::Saving, "a batch spread wider than the jitter allowance restarts the wait");
        report(id, 363, 0, 400);
        f.save();
        require(session() == Program::Saved && pulseTarget(f.volumes, doseKeys[0]) == 341, "and the weight settles after it");
        f.volumes.dose.setTarget(Preset(doseKeys[0]), DoseMode::Volumetric, 396, false);
    }
    for (bool failWrite : {true, false})
    {
        uint32_t id = 0;
        settle(id);
        report(id, 1, 0);
        report(id, 180, 200);
        report(id, 330, 150);
        report(id, 341, 10);
        report(id, 344, 5);
        f.volumes.dose.queueLearnedTarget(presetFor(doseKeys[1]), 5);
        f.save();
        require(session() == Program::Saving, "another dose's save cannot finish a settling program shot");
        report(id, 364, 0, 600);
        report(id, 364, 0, 1000);
        require(!f.observed.open() && session() == Program::Saving && !control.begin(1, doseKeys[0], millis(), std::nullopt),
                "no weight shot starts before the learned count is written");
        f.step(Event::CONTINUOUS);
        f.step(doseKeys[1]);
        f.step(Event::AUTO_BACKFLUSH);
        require(!f.observed.open() && f.observed.button() == Event::NONE && !f.observed.acceptsStart(),
                "the session's group starts no water before its result is written");
        arm(CommandResult::Busy, 360);
        require(session() == Program::Saving, "a released program shot keeps its result until it is written");
        testFailWrite = failWrite;
        f.save();
        testFailWrite = false;
        // 0.4 g over target at 165 pulses per 16.4 g: 4 of 365 pulses less.
        require(session() == (failWrite ? Program::Failed : Program::Saved) &&
                    pulseTarget(f.volumes, doseKeys[0]) == (failWrite ? 396u : 361u) &&
                    (weighed() == WeighedDose{361, 360, 99394}) == !failWrite,
                "a failed write ends the session unsaved; a small drip corrects the count and keeps its weight");
    }

    arm(CommandResult::Ok, 181);
    f.step(Event::CONTINUOUS);
    require(f.observed.open() && !control.owns(number), "continuous ignores the armed target");
    f.step(Event::CONTINUOUS_HELD);
    require(!f.observed.open() && f.state.programming.keypad() == ProgrammingTarget::NONE && session() == Program::Armed,
            "holding continuous cannot take an armed scale session");
    cancel(CommandResult::Ok);
    require(session() == Program::Idle && !f.volumes.scaleEnabled(), "canceling an armed session releases the scale");
    reportScale(control, {scale::Link::Ready, 50, millis()});
    require(!control.begin(number, doseKeys[0], millis(), std::nullopt),
            "a left-over ready sample cannot start a scale shot after cancellation");
    cancel(CommandResult::Ok);
    require(session() == Program::Idle, "canceling twice is harmless");
    journal.clear();
    arm(CommandResult::Ok, 170);
    testMillis += scale::sessionTimeoutMs - 1;
    arm(CommandResult::Ok, 181);
    testMillis += scale::sessionTimeoutMs - 1;
    reportScale(control, {scale::Link::Scanning, 0, millis()});
    require(session() == Program::Armed, "a session lasts two minutes from the latest arm");
    testMillis += 1;
    reportScale(control, {scale::Link::Scanning, 0, millis()});
    require(session() == Program::Failed && !f.volumes.scaleEnabled() && !f.state.programming.busy(),
            "an unused session times out and lets go of the scale and the keypad");
    require(!journal.entries().size, "routine expiry of an armed program is not an error");

    f.select();
    f.step(Event::CONTINUOUS);
    require(f.state.programming.keypad() == ProgrammingTarget::NONE, "keypad programming works again after expiry");

    require(f.volumes.dose.setTarget(Preset(doseKeys[0]), DoseMode::Volumetric, 400, false) == CommandResult::Ok &&
                weighed() == WeighedDose{361, 360, 99394},
            "editing the pulses keeps the measurement its weight follows from");
    f.select();
    f.step(doseKeys[0]);
    f.flow(20);
    f.step(Event::CONTINUOUS);
    f.save();
    require(pulseTarget(f.volumes, doseKeys[0]) == 20 && weighed() == WeighedDose{}, "a dose learned on the keypad has no weight");

    // In Brew by Weight, learning a pulse target would silently create an inactive dose.
    f.enableWeight(brew);
    arm(CommandResult::Invalid, 181);
}

// The app's page only shows the weight: everything else goes on as if it were closed.
void openProgramReservesNothing()
{
    using scale::Program;
    constexpr int number = activeGroups.back();
    GroupFixture f(number);
    auto &control = f.volumes.scale;
    auto &dose = f.volumes.dose;
    const auto session = [&] { return control.teachingState(); };
    const auto poll = [&] { reportScale(control, {scale::Link::Ready, 50, millis()}); };
    dose.setTarget(Preset(doseKeys[0]), DoseMode::Volumetric, 4, false);
    control.open();
    poll();
    require(f.volumes.scaleEnabled() && session() == Program::Idle && !f.state.programming.busy() && f.handler.idle(),
            "opening connects the scale and reserves nothing");
    require(dose.setName(Preset(0), "House", false) == CommandResult::Ok && dose.setMode(DoseMode::Timed, false) == CommandResult::Ok &&
                dose.setMode(DoseMode::Volumetric, false) == CommandResult::Ok &&
                dose.setTarget(Preset(doseKeys[0]), DoseMode::Volumetric, 4, false) == CommandResult::Ok,
            "settings can change while open");
    f.step(doseKeys[0]);
    require(f.observed.open() && !control.anyActive(), "a dose key pours its ordinary dose without the scale");
    f.flow(4);
    f.step();
    require(!f.observed.open(), "and stops at its own target");
    f.step(Event::AUTO_BACKFLUSH);
    require(f.observed.washing(), "a backflush starts while open");
    f.step(Event::CONTINUOUS);

    f.select();
    require(dose.arm(181, false) == CommandResult::Busy && session() == Program::Idle && f.state.programming.keypad() == f.own &&
                f.volumes.scaleEnabled(),
            "keypad programming started while open refuses the arm and goes on, with the scale still shown");
    f.step(doseKeys[0]);
    f.flow(20);
    f.step(Event::CONTINUOUS);
    require(dose.arm(181, false) == CommandResult::Busy, "the keypad reservation holds until its dose is saved");
    f.save();
    require(pulseTarget(f.volumes, doseKeys[0]) == 20 && dose.arm(181, false) == CommandResult::Ok, "then the page can arm");

    control.cancel();
    require(session() == Program::Idle && f.volumes.scaleEnabled(), "canceling the arm keeps the open page's scale");
    dose.arm(181, false);
    control.disarm();
    require(session() == Program::Idle && f.volumes.scaleEnabled(), "so does disarming");
    dose.arm(181, false);
    control.close();
    require(session() == Program::Armed && f.volumes.scaleEnabled(), "closing leaves an armed session and its scale alone");
    control.disarm();
    require(!f.volumes.scaleEnabled(), "with neither, the scale is released");

    // A page that was never closed ends by itself, a repeated request lasts for hours, across the clock's wrap.
    testMillis = UINT32_MAX - 30 * 60 * 1000;
    control.open();
    dose.arm(181, false);
    for (uint32_t minutes = 0; minutes < 120; ++minutes)
        for (int i = 0; i < 12; ++i)
        {
            testMillis += 5000;
            control.open();
            poll();
            const bool armed = session() == Program::Armed;
            require(f.volumes.scaleEnabled() && armed == (minutes * 12 + i + 1 < 24) && f.state.programming.busy() == armed,
                    "only the armed session times out");
        }
    testMillis += scale::openLeaseMs - 1;
    poll();
    require(f.volumes.scaleEnabled(), "a short dropout keeps the scale");
    testMillis += 1;
    poll();
    require(!f.volumes.scaleEnabled(), "a page that stopped asking loses the scale");

    // A phone that vanishes during its shot changes neither the shot nor its result.
    control.open();
    dose.arm(181, false);
    poll();
    f.step(doseKeys[0]);
    const auto tare = f.tare();
    testMillis += scale::openLeaseMs;
    reportScale(control, {scale::Link::Ready, 90, millis(), tare});
    f.flow(5);
    f.step();
    require(f.observed.open() && f.volumes.scaleEnabled(), "the shot keeps the scale after the page is gone");
    f.flow(5);
    reportScale(control, {scale::Link::Ready, 172, millis(), tare});
    f.step();
    testMillis += 1500;
    reportScale(control, {scale::Link::Ready, 181, millis(), tare});
    f.step();
    testMillis += 1000;
    reportScale(control, {scale::Link::Ready, 181, millis(), tare});
    f.step();
    f.save();
    require(session() == Program::Saved && !f.volumes.scaleEnabled() && !f.state.programming.busy(),
            "the saved shot releases the scale and the keypad");

    control.open();
    require(session() == Program::Saved, "opening the page again does not touch the result");
    f.enableWeight(brew);
    require(dose.arm(181, false) == CommandResult::Invalid && f.volumes.scaleEnabled(), "Brew by Weight refuses the arm");
    control.close();
    require(f.volumes.scaleEnabled(), "closing the page keeps the scale in Brew by Weight");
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
        volumes.dose.arm(360, false);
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

// Returns the dose expected once the weight settles.
WeighedDose closeTimedProgram(TimedWeightFixture &f, TimedCase scenario)
{
    if (scenario == TimedCase::NoPulses)
    {
        testMillis = 7150;
        testTimerEpochMs = int64_t(UINT32_MAX) + 1;
        f.report(341, 0);
        require(f.observed.open() && !f.group.snapshot().noFlow, "Timed learning ignores a 15-second pulse gap");
        testMillis += 11;
        reportScale(f.control, {scale::Link::Ready, 360, millis(), f.tareId});
        f.group.handleState(f.group.sample(), millis());
        testMillis += 7; // The valve's applied closure, not the decision time, ends learning.
        f.applyValve();
        // Closed after 15069 ms. The last 18 ms gained 1.9 g and the cup ends 0.5 g over target: 4.7 ms less.
        return {15064, 360, 105556};
    }
    if (scenario == TimedCase::PourLoss)
    {
        testMillis += 500;
        reportScale(f.control, {scale::Link::Scanning, 0, millis()});
        f.step();
        return {};
    }
    if (scenario == TimedCase::Pulses)
        f.flow(250); // Neither the old target nor the pulse count determines the new target.
    if (scenario == TimedCase::Overflow)
        testTimerEpochMs = int64_t(UINT32_MAX) + 1; // Valid low word, unrepresentable duration.
    f.report(360, scenario == TimedCase::Zero ? 0 : 1);
    return {1, 360, 36000000}; // 36 g in one millisecond.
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
        // final reading validates the shot and corrects its duration.
        for (int i = 0; i < 5; ++i)
            f.report(i % 2 ? 370 : 361, 900);
        f.report(375, 499);
        require(f.control.owns(f.number), "a moving weight is still settling at 4999 ms");
        f.report(365, 1);
    }
    else if (f.session() == Program::Saving)
        // 46.1 g is 10.1 g above target. At the target itself an overflowing duration stays uncorrected.
        f.report(scenario == TimedCase::InvalidWeight ? 461 : scenario == TimedCase::Overflow ? 360 : 361, 1500);
}
} // namespace

void timedWeightProgramming()
{
    using Case = TimedCase;
    for (auto scenario : {Case::NoPulses, Case::Pulses, Case::Zero, Case::Overflow, Case::PourLoss,
                          Case::SettleLoss, Case::InvalidWeight, Case::WriteFailure})
    {
        TimedWeightFixture f;
        const auto learned = closeTimedProgram(f, scenario);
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
        {
            expected.targets[unsigned(f.dose)] = learned.amount;
            expected.weighed[unsigned(f.dose)] = learned;
        }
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
            f.expectPreset(learned.amount);
    }
    journal.clear();
}

void timedWeightCancel()
{
    for (const bool stopKey : {true, false})
    {
        TimedWeightFixture f;
        f.report(341, 250);
        require(f.observed.open(), "the program is still pouring below its cutoff");
        if (!stopKey)
        {
            require(f.volumes.scale.cancel() == CommandResult::Ok, "app cancel is accepted during the pour");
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
        constexpr WeighedDose learned{615, 360, 58347}; // 36 g in 617 ms, 0.1 g over target: 1.7 ms less.
        f.report(360, 617);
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
        {
            expected.targets[unsigned(f.dose)] = learned.amount;
            expected.weighed[unsigned(f.dose)] = learned;
        }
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
    m.volumes.dose.arm(181, false);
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
                require(!f.observed.open() && f.state.programming.keypad() == ProgrammingTarget::NONE &&
                            f.state.programming.busy(),
                        "a pending keypad result reserves programming until persistence");
                f.save();
                require(!f.observed.open() && !f.state.programming.busy() &&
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
        f.volumes.dose.arm(360, false);
        reportScale(control, {scale::Link::Ready, 50, millis()});
        f.step(doseKeys[0]);
        const auto tare = f.tare();
        f.flow(100);
        reportScale(control, {scale::Link::Ready, 341, ++testMillis, tare});
        f.step();
        f.flow(10);
        reportScale(control, {scale::Link::Ready, 340, ++testMillis, tare, 340, 342});
        f.step();
        require(!f.observed.open(), "a peak in a batch must cut water");
        for (int i = 0; i < 3; ++i)
        {
            testMillis += 750;
            reportScale(control, {scale::Link::Ready, 360, millis(), tare});
            f.step();
        }
        f.save();
        require(f.volumes.scale.teachingState() == scale::Program::Saved &&
                    pulseTarget(f.volumes, doseKeys[0]) == 110,
                "a batch peak at the cutoff teaches the pulses of that pass");
        require(!journal.entries().size, "an accepted batch peak never reports a scale failure");
    }
    for (uint32_t cutoff : {18000u, 15000u, 14999u, 10000u})
    {
        GroupFixture f(number);
        f.history.load(f.preferences);
        require(f.volumes.dose.setTarget(Preset(doseKeys[0]), DoseMode::Volumetric, 80, false) == CommandResult::Ok, "seed previous weighted dose");
        auto &control = f.volumes.scale;
        f.volumes.dose.arm(360, false);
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
            report(elapsed / 60);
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
        f.volumes.dose.arm(181, false);
        require(rename(1, "Reserved") == CommandResult::Busy, "an armed program reserves settings");
        f.volumes.scale.cancel();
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
        both.volumes.dose.arm(181, false);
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

    m.volumes.dose.arm(181, false);
    auto shot = pourBoth(doseKeys[1]);
    require(m.volumes.scale.teachingState() == scale::Program::Running && shot.seq == 1 && shot.group == 1 &&
                shot.flags == 0 && shot.targetPulses == 7 && shot.outcome == uint8_t(shots::Outcome::Target),
            "a program shot on group two leaves group one's dose an ordinary shot with its target");
    m.tick(Event::NONE, Event::CONTINUOUS);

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
