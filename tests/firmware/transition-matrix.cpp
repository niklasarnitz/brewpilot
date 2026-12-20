#include "PanelModel.h"
#include "Scenarios.h"
#include "StateMachineFixture.h"
#include <initializer_list>
#include <sstream>
#include <utility>
#include <vector>

// Unlike decoded frames, raw scans must account for the 20 ms key debounce,
// 100 ms of uninterrupted zero and BLE writes arriving after output application.
void TareOracle::advance(bool stopDown, bool bleCancel, const scale::Sample &sample, uint32_t tare)
{
    downSamples = stopDown ? downSamples + 1 : 0;
    const bool zero = sample.tareId == tare && sample.low >= -1 && sample.high <= 1;
    zeroSamples = zero ? zeroSamples + 1 : 0;
    active = active && !canceled && downSamples < 3 && sample.link == scale::Link::Ready;
    water = active && (water || zeroSamples >= 11);
    canceled = bleCancel;
}

namespace
{
constexpr auto none = Event::NONE, stop = Event::CONTINUOUS, hold = Event::CONTINUOUS_HELD;
constexpr auto wash = Event::AUTO_BACKFLUSH;
enum class Tea { None, Press, Hold };

struct Step
{
    Event one = none, two = none;
    Tea tea = Tea::None;
    unsigned ms = 50, pulsesOne = 0, pulsesTwo = 0;
};

// Model in terms of the public button codes, deadlines and shared settings.
// A wash retains its button and cycle during the pause. Idle + ownership
// represents selection, and a dose + ownership represents learning.
struct Group
{
    Event button = none;
    unsigned count = 0, target = 0, deadline = 0, cycle = 0;
    bool paused = false;
    bool open() const { return button != none && !paused; }
};

struct Oracle
{
    Group groups[2]{};
    unsigned now = 0, owner = 0; // Wire codes: 1, 2, 3 (tea).
    unsigned doses[4] = {2, 0, 3, 4};
    unsigned teaMs = 3000, teaStart = 0, teaEnd = 0;
    // A pending write reserves programming but has no visible keypad owner.
    bool pending = false;
    Event learned = none;
    unsigned value = 0;

    void group(unsigned id, Event key, unsigned pulses)
    {
        auto &g = groups[id - 1];
        const bool mine = owner == id;
        if (g.button == wash)
        {
            if (key == stop || (now >= g.deadline && g.cycle == 2))
                g = {};
            else if (now >= g.deadline)
            {
                g.paused = !g.paused;
                if (!g.paused) ++g.cycle;
                g.deadline = now + (g.paused ? 5000 : 10000);
            }
            return;
        }
        if (g.button == none)
        {
            if (key == stop && mine)
                owner = 0;
            else if (key == wash && !owner && !pending)
                g = {wash, 0, 0, now + 10000, 1};
            else if (key == stop)
                g.button = stop;
            else if (unsigned(key) < 4 && (mine || doses[unsigned(key)]))
                g = {key, 0, mine ? 0 : doses[unsigned(key)], now + 15000};
            return;
        }

        g.count += pulses;
        if (g.button == stop)
        {
            if (key == hold && !owner)
            {
                g = {};
                if (!pending) owner = id;
            }
            if (key == stop) g = {};
            return;
        }
        // Pulses arrive at the end of the interval: a missed deadline wins
        // even over a simultaneous STOP with enough pulses to save a dose.
        if (now >= g.deadline || key == stop || (g.target && g.count >= g.target))
        {
            if (mine)
            {
                owner = 0;
                if (now < g.deadline && key == stop)
                {
                    pending = true;
                    learned = g.button;
                    value = g.count;
                }
            }
            g = {};
        }
        else if (pulses)
            g.deadline = now + 15000;
    }

    void advance(Step s)
    {
        now += s.ms;
        group(1, s.one, s.pulsesOne);
        if constexpr (GROUP_TWO_ACTIVE) group(2, s.two, s.pulsesTwo);
        if (s.tea == Tea::Hold && !owner && !pending)
        {
            owner = 3;
            teaStart = 0;
        }
        else if (s.tea == Tea::Press)
        {
            if (!teaStart)
            {
                teaStart = now;
                teaEnd = now + teaMs;
            }
            else
            {
                if (owner == 3)
                {
                    // Unlike shared doses, the learned tea time is visible
                    // immediately, even while a group defers the flash write.
                    pending = true;
                    teaMs = now - teaStart;
                    owner = 0;
                }
                teaStart = 0;
            }
        }
        else if (owner != 3 && now >= teaEnd)
            teaStart = 0;

        if (pending && !teaStart && !groups[0].open() && !groups[1].open())
        {
            if (learned != none && value) doses[unsigned(learned)] = value;
            learned = none;
            pending = false;
        }
    }

    void check(StateMachineFixture &machine) const
    {
        const auto actual = machine.handler.snapshot();
        const bool one = groups[0].open(), two = groups[1].open(), tea = teaStart != 0;
        const unsigned flags = (one || two) * 2 + tea * 4 + one * 8 + two * 16;
        require((actual.flags & 31u) == flags, "fill/pump/tea/group flags");
        require(actual.programming == owner && machine.state.programming.busy() == bool(owner || pending),
                "programming reservation");
        for (unsigned i : {0u, 1u})
        {
            const auto &g = groups[i];
            const auto &a = i ? actual.two : actual.one;
            require(a.button == unsigned(g.button) && a.cycle == g.cycle && a.current == g.count && a.target == g.target,
                    i ? "group 2 button/cycle/pulses/target" : "group 1 button/cycle/pulses/target");
        }
        for (unsigned i = 0; i < 4; ++i)
            require(machine.volumes.getFlowMeterSetting(Event(i)) == doses[i], "shared dose");
        require(machine.volumes.getTeaWaterSetting() == teaMs, "tea duration");
        const auto &r = machineConfig.relayConfig;
        require(testPins[pins::RELAY_GROUP_ONE] == (one != r.groupOneInverted), "group 1 relay");
        require(testPins[pins::RELAY_GROUP_TWO] == (two != r.groupTwoInverted), "group 2 relay");
        require(testPins[pins::RELAY_TEA] == (tea != r.teaInverted), "tea relay");
        require(testPins[pins::RELAY_PUMP] == ((one || two) != r.pumpInverted), "pump relay");
        require(testPins[pins::RELAY_BOILER_FILL] == r.boilerFillInverted, "fill relay");
    }
};

void replay(std::initializer_list<Step> steps)
{
    StateMachineFixture machine;
    Oracle model;
    for (unsigned i = 0; i < 4; ++i)
        if (model.doses[i]) machine.volumes.writeFlowMeterSetting(Event(i), model.doses[i]);
    machine.volumes.writeTeaWaterSetting(model.teaMs);
    machine.volumes.saveBackflushCycles(2, false);
    unsigned tick = 0;
    try
    {
        for (auto s : steps)
        {
            ++tick;
            model.advance(s);
            testMillis += s.ms;
            machine.pulses(1, s.pulsesOne);
            if constexpr (GROUP_TWO_ACTIVE) machine.pulses(2, s.pulsesTwo);
            machine.tick(s.one, s.two, s.tea == Tea::Press, 0, s.tea == Tea::Hold);
            model.check(machine);
        }
    }
    catch (const std::exception &e)
    {
        std::ostringstream out;
        out << (machineConfig.groupTwoActive ? "M29" : "S27") << " tick " << tick << ": " << e.what()
            << " (G1,G2,tea=none/press/hold:0/1/2,ms,p1,p2)";
        for (auto s : steps)
            out << " [" << int(s.one) << ',' << int(s.two) << ',' << int(s.tea) << ',' << s.ms
                << ',' << s.pulsesOne << ',' << s.pulsesTwo << ']';
        throw std::runtime_error(out.str());
    }
}
}

void boundedTransitionMatrix()
{
    // Every ordered pair of complete decoded panel frames. Unlike raw scans,
    // holds are events, not inferred from the preceding key or its duration.
    std::vector<Step> frames;
    for (unsigned a = 0; a < 8; ++a)
        for (unsigned b = machineConfig.groupTwoActive ? 0 : unsigned(none); b < 8; ++b)
            for (Tea tea : {Tea::None, Tea::Press, Tea::Hold})
                frames.push_back({Event(a), Event(b), tea, 50, 1, machineConfig.groupTwoActive ? 2u : 0u});
    for (auto a : frames)
        for (auto b : frames)
            replay({a, b});

    // Exhaust all four-step words over a smaller alphabet, mirrored for M29.
    // Four ticks suffice to select, learn and save, or finish two wash cycles.
    for (int group : activeGroups)
    {
        Step alphabet[] = {
            {}, {stop}, {hold, none, Tea::None, 2000}, {Event::LEFT_SINGLE_ESPRESSO}, {wash},
            {none, none, Tea::Press}, {none, none, Tea::Hold, 2000},
            {none, none, Tea::None, 3000, 2},
            {none, none, Tea::None, 10000}, {none, none, Tea::None, 5000},
            {none, none, Tea::None, 14999, 1}, {stop, none, Tea::None, 15000, 2},
            {Event::RIGHT_DOUBLE_ESPRESSO, stop, Tea::Press}, {stop, hold, Tea::Hold, 2000, 3}};
        for (auto &s : alphabet)
        {
            if constexpr (!GROUP_TWO_ACTIVE) s.two = none;
            if (group == 2)
            {
                std::swap(s.one, s.two);
                std::swap(s.pulsesOne, s.pulsesTwo);
            }
        }
        for (auto a : alphabet)
            for (auto b : alphabet)
                for (auto c : alphabet)
                    for (auto d : alphabet)
                        replay({a, b, c, d});
    }
}
