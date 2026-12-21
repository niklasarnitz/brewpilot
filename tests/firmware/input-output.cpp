#include "PanelModel.h"
#include "RelayInterlock.h"
#include "Scenarios.h"
#include "StateMachineFixture.h"
#include "input/InputHandler.h"
#include "input/matrix/LaCimbaliM29ButtonMatrixHandler.h"
#include <esp_timer.h>

namespace
{
#if defined(BREWPILOT_MACHINE_RANCILIO_S27)
constexpr unsigned backflushKey = stopKey;
constexpr unsigned chordWindow = 150;
#else
constexpr unsigned backflushKey = 3;
constexpr unsigned chordWindow = 0;
#endif
#if defined(BREWPILOT_MACHINE_LA_CIMBALI_M29_SELECT)
void physicalM29MatrixDecoding()
{
    ButtonMatrixState state{};
    LaCimbaliM29ButtonMatrixHandler matrix(state);
    matrix.initializePins();
    testDigitalReadHook = readPanelPin;

    constexpr bool GroupButtonMatrixState::* fields[] = {
        &GroupButtonMatrixState::leftSingleDose, &GroupButtonMatrixState::leftDoubleDose,
        &GroupButtonMatrixState::rightSingleDose, &GroupButtonMatrixState::rightDoubleDose,
        &GroupButtonMatrixState::continuous};
    const GroupButtonMatrixState *groups[] = {&state.groupOne, &state.groupTwo};
    for (unsigned mask = 0; mask < (1u << 11); ++mask)
    {
        for (unsigned group = 0; group < 2; ++group)
            for (unsigned key = 0; key < 5; ++key)
                panelKeys[group][key] = mask & (1u << (group * 5 + key));
        panelTea = mask & (1u << 10);
        for (int sample = 0; sample < 3; ++sample)
        {
            if (sample == 2)
                releasePanel();
            matrix.handle();
            for (unsigned group = 0; group < 2; ++group)
                for (unsigned key = 0; key < 5; ++key)
                    if (groups[group]->*fields[key] != panelKeys[group][key])
                        throw std::runtime_error("M29 group/key decode mismatch for mask " + std::to_string(mask));
            if (state.tea != panelTea)
                throw std::runtime_error("M29 tea decode mismatch for mask " + std::to_string(mask));
        }
    }
    testDigitalReadHook = nullptr;
    std::cout << "PASS: M29 ButtonMatrixState for all 2048 keypad combinations, including hold and release\n";
}

void physicalM29ScanDrive()
{
    static constexpr int rows[] = {33, 32, 13, 14, 19};
    // Include a stale HIGH latch so enabling OUTPUT before clearing it fails.
    for (int row : rows)
    {
        testPinModes[row] = INPUT;
        testPins[row] = row == 33 ? HIGH : LOW;
    }
    static bool droveHigh;
    static unsigned maxDrivenLow;
    droveHigh = false;
    maxDrivenLow = 0;
    testGpioChangeHook = [] {
        unsigned drivenLow = 0;
        for (int row : rows)
            if (testPinModes[row] == OUTPUT)
            {
                droveHigh |= testPins[row] == HIGH;
                drivenLow += testPins[row] == LOW;
            }
        if (drivenLow > maxDrivenLow)
            maxDrivenLow = drivenLow;
    };
    auto rowsReleased = [&] {
        for (int row : rows)
            if (testPinModes[row] != INPUT)
                return false;
        return true;
    };

    ButtonMatrixState state{};
    LaCimbaliM29ButtonMatrixHandler matrix(state);
    matrix.initializePins();
    const bool idleAfterInit = rowsReleased();
    testDigitalReadHook = readPanelPin;
    panelKeys[0][0] = panelKeys[0][2] = true; // Left + right share a return.
    matrix.handle();
    releasePanel();
    testDigitalReadHook = nullptr;
    testGpioChangeHook = nullptr;

    if (droveHigh || maxDrivenLow > 1)
        throw std::runtime_error("M29 scan drove HIGH: " + std::to_string(droveHigh) +
                                 "; maximum simultaneous LOW outputs: " + std::to_string(maxDrivenLow));
    require(idleAfterInit && rowsReleased(), "M29 scan lines must be high-Z after setup and between scans");
    std::cout << "PASS: M29 scan rows stay high-Z except for one LOW output, with no HIGH transients\n";
}
#endif

struct PanelDecoder
{
    ButtonEvent events{};
    InputHandler input{events};
    PanelDecoder() { input.setup(); }
};

PanelDecoder &panelDecoder()
{
    // Match firmware's process-lifetime InputHandler, including its matrix
    // driver. Release keys between scenarios to reset the real edge counters.
    static PanelDecoder decoder;
    return decoder;
}

struct GpioMachine : StateMachineFixture
{
    PanelDecoder &decoder;

    explicit GpioMachine(uint32_t teaDuration = 3000) : GpioMachine(panelDecoder(), teaDuration)
    {
        // Settled-contact scenarios begin with an already released panel, without shifting test deadlines.
        testMillis -= 20;
        decoder.input.readInputs(state, {}, volumes.dose.intent());
        testMillis += 20;
        decoder.input.readInputs(state, {}, volumes.dose.intent());
    }

    explicit GpioMachine(PanelDecoder &decoder, uint32_t teaDuration = 3000) : decoder(decoder)
    {
        releasePanel();
        testDigitalReadHook = readPanelPin;
        const unsigned settings[] = {5, 8, 11, 14};
        for (unsigned key = 0; key < 4; ++key)
            require(volumes.writeFlowMeterSetting(panelEvents[key], settings[key]), "seed physical panel dose");
        if (teaDuration != 0)
            require(volumes.writeTeaWaterSetting(teaDuration), "seed physical panel tea duration");
    }

    ~GpioMachine()
    {
        releasePanel();
        decoder.input.readInputs(state, {}, volumes.dose.intent());
        testDigitalReadHook = nullptr;
    }

    // The scenarios describe settled contacts: every key change happened 20 ms before the last tick, so
    // the debounce time has passed by this one. keyDebounce() covers the debounce itself.
    void tickPanel(uint32_t elapsed = 50)
    {
        testMillis -= 20;
        decoder.input.sampleKeys();
        testMillis += 20 + elapsed;
        scanPanel();
    }

    void scanPanel() { scanPanel(volumes.dose.intent()); }

    void scanPanel(DoseIntent doseIntent, InputHandler::CalibrationArm arm = {})
    {
        decoder.input.readInputs(state, arm, doseIntent);
        events = decoder.events;
        handler.handleState();
        handler.applyOutputs(actor);
        save();
    }

    void expectWater(bool one, bool two, bool tea, bool fill = false, int line = __builtin_LINE())
    {
        if (state.groupOne.open() != one || state.groupTwo.open() != two ||
            state.outputs().tea != tea || state.outputs().fill != fill)
            throw std::runtime_error("unexpected water state at input-output.cpp:" + std::to_string(line));
        // Use connector pin numbers, not the aliases whose mapping we're testing.
        require(testPins[4] == (one ? outputOn : outputOff) &&
                    testPins[2] == (two ? outputOn : outputOff) &&
                    testPins[15] == (tea ? outputOn : outputOff) &&
                    testPins[18] == (fill ? outputOn : outputOff) &&
                    testPins[5] == ((one || two || fill) ? outputOn : outputOff),
                "physical valves and pump must match expected outputs and machine polarity");
    }

    void selectFromPanel(unsigned group = 0)
    {
        panelKeys[group][stopKey] = true;
        tickPanel();
        expectWater(group == 0 && !chordWindow, group == 1, false);
        for (int sample = 2; sample < 41; ++sample)
        {
            tickPanel();
            expectWater(group == 0 && unsigned(sample - 1) * 50 >= chordWindow, group == 1, false);
        }
        tickPanel();
        expectWater(false, false, false);
        const auto owner = group == 0 ? ProgrammingTarget::GROUP_ONE : ProgrammingTarget::GROUP_TWO;
        require((group == 0 ? events.groupOne : events.groupTwo) == Event::CONTINUOUS_HELD &&
                    state.programming.keypad() == owner,
                "a two-second hold must enter programming without water");
        tickPanel();
        require((group == 0 ? events.groupOne : events.groupTwo) == Event::NONE && state.programming.keypad() == owner,
                "held panel key must not repeatedly enter programming");
        panelKeys[group][stopKey] = false;
        tickPanel();
    }

    void selectTeaFromPanel()
    {
        panelTea = true;
        for (int sample = 1; sample <= 41; ++sample)
            tickPanel();
        expectWater(false, false, false);
        require(events.tea == ButtonEventType::BUTTON_HELD && state.programming.keypad() == ProgrammingTarget::TEA,
                "holding Tea for two seconds reserves its own programming session");
        tickPanel();
        require(events.tea == ButtonEventType::BUTTON_NONE && state.programming.keypad() == ProgrammingTarget::TEA,
                "the next Tea sample must not repeat or cancel programming");
        panelTea = false;
        tickPanel();
    }
};

#if defined(BREWPILOT_MACHINE_RANCILIO_S27)
void expectLeds(unsigned lit)
{
    constexpr int pins[] = {33, 32, 19, 13, 14};
    for (unsigned key = 0; key < 5; ++key)
        require(testPinModes[pins[key]] == OUTPUT && testPins[pins[key]] == ((lit & (1u << key)) ? LOW : HIGH),
                "S27 active-low LEDs must follow the accepted group operation");
}

void physicalS27Leds()
{
    GpioMachine machine;
    panelKeys[0][stopKey] = true;
    machine.tickPanel();
    expectLeds(0);
    machine.tickPanel(150);
    expectLeds(1u << stopKey);
    releasePanel();
    machine.tickPanel();
    expectLeds(1u << stopKey);
    panelKeys[0][stopKey] = true;
    machine.tickPanel();
    expectLeds(0);
    releasePanel();
    machine.tickPanel();

    machine.selectFromPanel();
    testMillis = 3499;
    machine.tickPanel(0);
    expectLeds(1u << stopKey);
    machine.tickPanel(1);
    expectLeds(0);
    panelKeys[0][2] = true;
    machine.tickPanel();
    expectLeds(1u << 2);
    releasePanel();
    machine.tickPanel(450);
    expectLeds((1u << 2) | (1u << stopKey));
    panelKeys[0][stopKey] = true;
    machine.tickPanel();
    expectLeds(0);
    releasePanel();
    machine.tickPanel();

    panelKeys[0][0] = panelKeys[0][backflushKey] = true;
    testMillis = UINT32_MAX - 200;
    machine.tickPanel();
    expectLeds(1);
    releasePanel();
    // One full sweep, including both turns and the millis() rollover.
    for (unsigned mask : {3u, 6u, 12u, 24u, 16u, 24u, 12u, 6u, 3u, 1u})
    {
        machine.tickPanel(100);
        expectLeds(mask);
        machine.tickPanel(50);
    }
    expectLeds(1);
    machine.tickPanel(8500);
    machine.expectWater(false, false, false);
    expectLeds(12);
    machine.tickPanel(50);
    expectLeds(4);
    panelKeys[0][stopKey] = true;
    machine.tickPanel();
    expectLeds(0);
    releasePanel();
    machine.tickPanel();
    panelKeys[0][0] = panelKeys[0][backflushKey] = true;
    machine.tickPanel();
    expectLeds(1);
}
#endif

void physicalDoseButtons()
{
    const unsigned targets[] = {5, 8, 11, 14};
    for (unsigned group = 0; group < panelGroups; ++group)
        for (unsigned key = 0; key < 4; ++key)
        {
            GpioMachine machine;
            machine.tickPanel();
            machine.expectWater(false, false, false);
            panelKeys[group][key] = true;
            machine.tickPanel();
            if (key == 0 && chordWindow)
                machine.tickPanel(chordWindow);
            require(machine.events.groupOne == (group == 0 ? panelEvents[key] : Event::NONE) &&
                        machine.events.groupTwo == (group == 1 ? panelEvents[key] : Event::NONE),
                    "physical dose contact must decode to exactly its group and dose");
            machine.expectWater(group == 0, group == 1, false);
            machine.tickPanel();
            require(machine.events.groupOne == Event::NONE && machine.events.groupTwo == Event::NONE,
                    "held physical dose contact must not repeat its event");
#if defined(BREWPILOT_MACHINE_RANCILIO_S27)
            expectLeds(1u << key);
            releasePanel();
            machine.tickPanel();
            expectLeds(1u << key);
#endif
            if constexpr (machineConfig.hasFlowMeters)
            {
                machine.pulses(group + 1, targets[key] - 1);
                machine.tickPanel();
                machine.expectWater(group == 0, group == 1, false);
                machine.pulses(group + 1, 1);
                machine.tickPanel();
            }
            else
            {
                machine.tickPanel(10000);
                machine.expectWater(group == 0, group == 1, false);
                panelKeys[group][stopKey] = true;
                machine.tickPanel();
            }
            machine.expectWater(false, false, false);
#if defined(BREWPILOT_MACHINE_RANCILIO_S27)
            expectLeds(0);
#endif
            machine.tickPanel();
            machine.expectWater(false, false, false);
            require(machine.volumes.getFlowMeterSetting(panelEvents[key]) == targets[key],
                    "physical normal extraction must not overwrite its setting");
        }
}

void scaleRelayInterlock()
{
    for (int group : activeGroups)
    {
        const int valve = group == 1 ? 4 : 2;
        {
            StateMachineFixture m;
            prepareCalibration(m, group);
            m.handler.applyOutputs(m.actor);
            m.actor.scaleLost(scale::ClientSlot::Secondary);
            require(testPins[valve] && testPins[5], "an unrelated slot cannot cut a guarded shared-scale valve");
            m.actor.scaleLost(scale::ClientSlot::Primary);
            require(!testPins[valve] && !testPins[5], "the owning slot cuts guarded water immediately");
        }
        {
            StateMachineFixture m;
            prepareCalibration(m, group);
            m.handler.applyOutputs(m.actor);
            testMillis += scale::staleAfterMs - 1;
            m.handler.handleState();
            testBeforeCritical = [] { ++testMillis; testBeforeCritical = nullptr; };
            m.handler.applyOutputs(m.actor);
            const auto &wear = m.handler.usageCounters().values().groups[group - 1];
            require(!testPins[valve] && wear[size_t(usage::Group::ValveMs)] == scale::staleAfterMs,
                    "expiry at a guarded GPIO write samples the actual closing edge, after the frame's decision");
        }
        for (int edge : {1, 2})
        for (bool expire : {false, true})
        for (bool fill : {false, true})
        {
            if (fill && edge == 2)
                continue; // The boiler authorizes the pump independently.
            StateMachineFixture m;
            if (fill)
                testProbe = 3000;
            prepareCalibration(m, group);
            testMillis += scale::staleAfterMs - 1;
            static int untilEdge;
            static bool valveRose, pumpRose, expireAtEdge;
            expireAtEdge = expire;
            untilEdge = edge;
            valveRose = pumpRose = false;
            // Revoke after the frame check but before the indivisible GPIO commit.
            testBeforeCritical = [] {
                if (--untilEdge == 0)
                {
                    testBeforeCritical = nullptr;
                    if (expireAtEdge)
                        ++testMillis;
                    else
                        DigitalOutput::inhibit(scale::Sample::pendingLosses);
                }
            };
            testGpioChangeHook = [] {
                valveRose |= testPins[4] || testPins[2];
                pumpRose |= testPins[5];
            };
            m.handler.applyOutputs(m.actor);
            testGpioChangeHook = nullptr;
            require(!untilEdge && pumpRose == fill && valveRose == (edge == 2),
                    "a veto must prevent the selected edge without cutting boiler demand");
            if (!expire)
                --scale::Sample::pendingLosses;
            require(!testPins[valve] && !m.state.groupValveOpen(), "veto must close the valve and abort the frame");
        }
        for (int position = 1; position <= 3 + int(panelGroups); ++position)
        {
            StateMachineFixture m;
            prepareCalibration(m, group);
            static int remaining;
            static bool latePump, lateValve;
            remaining = position;
            latePump = lateValve = false;
            // Model a cutoff waiting for the actuator lock.
            testGpioChangeHook = [] {
                if (--remaining == 0)
                    ++scale::Sample::pendingLosses;
                if (remaining < 0)
                {
                    latePump |= testPins[5];
                    lateValve |= testPins[4] || testPins[2];
                }
            };
            m.handler.applyOutputs(m.actor);
            testGpioChangeHook = nullptr;
            require(remaining <= 0, "the fault must reach the selected relay write");
            --scale::Sample::pendingLosses;
            require(!testPins[valve] && !testPins[5] && !m.state.groupValveOpen() && !m.volumes.scale.activeGroup(),
                    "loss during any relay write must abort within the same pass");
            require(position >= 2 + group || !lateValve, "loss before the valve must prevent even a transient open");
            require(position == 3 + int(panelGroups) || !latePump, "loss before pump activation must prevent a pulse");
        }
        for (int other = 0; other <= int(panelGroups); ++other)
        {
            StateMachineFixture m;
            // No other demand, a dry boiler, or the opposite group pouring.
            if (other == group)
                testProbe = 3000;
            const auto token = prepareCalibration(m, group);
            m.handler.applyOutputs(m.actor);
            if (other && other != group)
                m.tick(other == 1 ? Event::CONTINUOUS : Event::NONE, other == 2 ? Event::CONTINUOUS : Event::NONE);
            require(testPins[valve] && testPins[5], "valid authorization must open water");
            const auto &machine = m.handler.usageCounters().values().machine;
            const auto before = machine[size_t(usage::Machine::PumpMs)];
            testMillis += 17;
            m.actor.scaleLost();
            require(!testPins[valve] && testPins[5] == bool(other) && testPins[18] == (other == group) &&
                        testPins[group == 1 ? 2 : 4] == (other && other != group),
                    "loss must cut only the weighed valve immediately and preserve independent pump demand");
            m.volumes.scale.update({scale::Link::Ready, 0, millis(), token});
            m.tick();
            require(!testPins[valve] && !m.volumes.scale.activeGroup(), "a reconnect cannot resume the old tare");
            require(machine[size_t(usage::Machine::PumpMs)] - before == (other ? 67u : 17u),
                    "pump runtime follows asynchronous cutoff unless independent demand keeps the relay on");
        }
    }
}

// Every nonempty key combination on every installed group, at each scan straddling a save.
void contactsAcrossSave()
{
    for (int number : activeGroups)
    for (bool calibration : {false, true})
    for (int offset : {-30, -20, -10, 0})
    for (unsigned mask = 1; mask < 32; ++mask)
    {
        PanelDecoder decoder;
        GpioMachine m(decoder);
        auto &s = m.volumes.scale;
        if (calibration)
            s.calibrate(1, number);
        else
        {
            m.volumes.configureScale({2, 1, 1}, false);
            m.volumes.configureScale({2, 2, 2, 181}, false);
        }
        const auto scan = [&](unsigned ms) {
            testMillis += ms;
            m.scanPanel(m.volumes.dose.intent());
        };
        scan(0);
        scan(20);
        s.update({scale::Link::Ready, 50, millis()});
        const auto key = calibration ? Event::CONTINUOUS : panelEvents[0];
        m.tick(number == 1 ? key : Event::NONE, number == 2 ? key : Event::NONE);
        const auto tare = s.tareRequest();
        const auto weigh = [&](int value, unsigned ms) {
            testMillis += ms;
            s.update({scale::Link::Ready, value, millis(), tare});
            scan(0);
        };
        weigh(0, 0);
        weigh(0, 100);
        m.expectWater(number == 1, number == 2, false);
        m.pulses(number, 9);
        const int target = calibration ? 2000 : 181;
        weigh(target, 100);
        weigh(target, 750);
        weigh(target, 710);
        for (int t = -30; t <= 200; t += 10)
        {
            if (t == offset)
                for (int i = 0; i < 5; ++i)
                    panelKeys[number - 1][i] = mask & (1u << i);
            weigh(target, 10);
            m.expectWater(false, false, false);
            if (t == -10 || t == 0)
            {
                const bool saved = t == 0;
                require(calibration ? s.calibrationState() == (saved ? doses::Calibration::Saved : doses::Calibration::Settling)
                                    : scale::Program(m.volumes.scaleStatus()[5]) == (saved ? scale::Program::Saved : scale::Program::Saving),
                        "the session must transition from settling to saved on the deadline");
            }
        }
        require(calibration ? testStorage.at("FM_PPL_" + std::to_string(number)) == 45 : testStoredDose(0) == 9,
                "nine pulses must persist as 45 pulses per litre at 200 g or as the learned dose");
        require(!m.state.programming.busy(), "save must complete despite blocked contacts");
        releasePanel();
        scan(10);
        scan(20);
        m.expectWater(false, false, false);
        panelKeys[number - 1][stopKey] = true;
        scan(10);
        scan(20);
        scan(160);
        m.expectWater(number == 1, number == 2, false);
    }
}

void contactsAcrossCalibrationArm()
{
    enum class Contact { Fresh, Debouncing, PendingRelease, Stop };
    for (int group : activeGroups)
    for (Contact contact : {Contact::Fresh, Contact::Debouncing, Contact::PendingRelease, Contact::Stop})
    {
        if (contact == Contact::PendingRelease && !chordWindow)
            continue;
        PanelDecoder decoder;
        GpioMachine m(decoder);
        auto &control = m.volumes.scale;
        bool armed = false;
        const auto scan = [&](int passes) {
            while (passes--)
            {
                testMillis += 10;
                control.update({scale::Link::Ready, 50, millis()});
                const int target = armed ? group : 0;
                m.scanPanel(m.volumes.dose.intent(), {target, target});
            }
        };
        scan(3);
        if (contact == Contact::Stop)
            m.tick(group == 1 ? Event::CONTINUOUS : Event::NONE, group == 2 ? Event::CONTINUOUS : Event::NONE);
        panelKeys[group - 1][stopKey] = true;
        if (contact == Contact::PendingRelease)
        {
            scan(3);
            releasePanel();
            scan(2); // S27 would replay Continuous on the next scan.
        }
        else if (contact != Contact::Fresh)
            scan(1);

        armed = true; // BLE runs after the panel scan. Simulate the boundary even for a running group.
        if (contact == Contact::Stop)
        {
            m.expectWater(group == 1, group == 2, false);
            scan(2);
            m.expectWater(false, false, false);
            continue;
        }
        require(control.calibrate(1, group) == 0, "arm calibration between scans");
        if (contact != Contact::Fresh)
        {
            scan(20);
            if (contact == Contact::Debouncing)
            {
                releasePanel();
                scan(2);
                panelKeys[group - 1][stopKey] = true;
                scan(20);
                releasePanel();
                scan(3);
            }
            m.expectWater(false, false, false);
            require(control.calibrationState() == doses::Calibration::Armed && !control.tareRequest(),
                    "pre-arm Continuous must not start calibration, even on replay or bounce");
            panelKeys[group - 1][stopKey] = true;
        }
        scan(3 + chordWindow / 10);
        require(control.calibrating() && control.tareRequest(), "a fresh armed Continuous must start tare");
    }
}

void physicalDoseSettingChanges()
{
    enum class Source { Ble, Mqtt, Learned, ScaleTarget };
    for (int group : activeGroups)
    for (Source source : {Source::Ble, Source::Mqtt, Source::Learned, Source::ScaleTarget})
    for (bool pending : {false, true})
    {
        if (pending && !chordWindow)
            continue;
        PanelDecoder decoder;
        GpioMachine m(decoder);
        auto &control = m.volumes.scale;
        const bool byWeight = source == Source::ScaleTarget;
        if (byWeight)
            require(m.volumes.dose.setMode(DoseMode::BrewByWeight, true, false) == 0, "confirm weight mode");
        const auto scan = [&](int passes) {
            while (passes--)
            {
                if (byWeight)
                    control.update({scale::Link::Ready, 50, millis()});
                m.scanPanel(m.volumes.dose.intent());
                testMillis += 10;
            }
        };
        scan(3);
        const unsigned key = pending ? 0 : 1;
        if (byWeight)
            require(m.volumes.dose.setWeightTarget(key, 180, false) == 0, "seed a weight target");
        else
            require(m.volumes.setDose(key, 5, false) == 0, "seed five-pulse dose");
        panelKeys[group - 1][key] = true;
        scan(pending ? 3 : 1);
        if (pending)
        {
            releasePanel();
            scan(2); // The next scan would replay the S27 first dose on release.
        }
        const bool busy = m.state.backflushSettingBusy() || m.state.programming.busy();
        if (source == Source::Ble)
            m.volumes.configureDoses({1, 8, 2, 0, 15, 39, 3, 0, 4, 0}, busy);
        else if (source == Source::Mqtt)
            require(m.volumes.setDose(key, 9, busy) == 0, "save MQTT dose");
        else if (byWeight)
            require(m.volumes.dose.setWeightTarget(key, 425, busy) == 0, "change only the weight target");
        else
        {
            m.volumes.queueLearnedDose(panelEvents[key], 9);
            m.volumes.saveLearnedSettings();
        }
        scan(20);
        m.expectWater(false, false, false);
        require(!control.tareRequest(), "stale dose must not start a tare");
        releasePanel();
        scan(3);
        panelKeys[group - 1][key] = true;
        scan(20);
        if (byWeight)
        {
            require(control.activeGroup() == group && control.tareRequest(), "fresh dose must request tare");
            continue;
        }
        const unsigned target = source == Source::Ble ? (pending ? 2 : 9999) : 9;
        require(m.volumes.getFlowMeterSetting(panelEvents[key]) == target, "changed dose must be live");
        m.expectWater(group == 1, group == 2, false);
        m.pulses(group, target);
        scan(1);
        m.expectWater(false, false, false);
    }
}

void physicalDoseIntentChanges()
{
    for (bool tea : {false, true})
    {
        PanelDecoder decoder;
        GpioMachine machine(decoder);
        const auto scan = [&](int passes, DoseIntent intent = {}) {
            while (passes--)
            {
                machine.scanPanel(intent);
                testMillis += 10;
            }
        };
        scan(3);
        panelTea = tea;
        panelKeys[0][1] = !tea;
        scan(3);
        machine.expectWater(!tea, false, tea);
        releasePanel();
        scan(3);
        if (tea)
        {
            testMillis += 2960;
            panelTea = true;
        }
        else
        {
            machine.pulses(1, 8);
            panelKeys[0][stopKey] = true;
        }
        scan(1); // Automatic close on the first raw Stop sample.
        machine.expectWater(false, false, false);
        scan(210);
        machine.expectWater(false, false, false);
        require(!machine.state.programming.busy(), "a late Stop cannot restart water or arm programming");
        releasePanel();
        scan(3);
        panelKeys[0][stopKey] = true;
        scan(20);
        machine.expectWater(true, false, false);
        DoseIntent updated;
        updated.settingsRevision = 1;
        scan(190, updated);
        machine.expectWater(false, false, false);
        require(!machine.state.programming.busy(), "a stale Continuous hold only stops the pour");
    }

    enum class Change { Expire, Cancel, Mode };
    for (Change change : {Change::Expire, Change::Cancel, Change::Mode})
    {
        PanelDecoder decoder;
        GpioMachine machine(decoder);
        auto &control = machine.volumes.scale;
        testMillis = 0;
        if (change == Change::Mode)
            require(machine.volumes.dose.setMode(DoseMode::BrewByWeight, true, false) == 0, "confirm weight mode");
        else
        {
            machine.volumes.configureScale({2, 1, 1}, false);
            machine.volumes.configureScale({2, 2, 2, 181}, false);
            require(scale::Program(machine.volumes.scaleStatus()[5]) == scale::Program::Armed, "arm weight program");
        }
        const auto scan = [&] {
            control.update({scale::Link::Scanning, 0, millis()});
            machine.scanPanel(machine.volumes.dose.intent());
            testMillis += 10;
        };
        const auto dry = [&](int passes) {
            while (passes--)
            {
                scan();
                machine.expectWater(false, false, false);
                require(machine.events.groupOne == Event::NONE, "stale dose or chord must not replay");
            }
        };
        dry(3);
        testMillis = change == Change::Expire ? 119990 : 100;
        panelKeys[0][0] = true;
        if (change == Change::Expire)
            dry(1); // The program expires at 120000, halfway through debounce.
        else
        {
            for (int i = 0; i < 3; ++i)
                scan(); // Already held on M29; pending in the S27 chord decoder.
            machine.expectWater(false, false, false);
            if (change == Change::Cancel)
                machine.volumes.configureScale({2, 3, 0}, false);
            else
            {
                require(machine.volumes.dose.setMode(DoseMode::Volumetric, true, false) == 0, "confirm volumetric mode");
                require(machine.volumes.setDose(0, 8, false) == 0, "program a new target after switching modes");
            }
        }
        dry(20);
        require(!machine.volumes.scaleEnabled(), "weight intent ended");
        panelKeys[0][backflushKey] = true;
        dry(3);
        releasePanel();
        dry(1);
        panelKeys[0][1] = true;
        dry(3); // A brief all-up bounce does not clear the chord.
        releasePanel();
        dry(3);
        panelKeys[0][0] = true;
        for (unsigned i = 0; i < 3 + chordWindow / 10; ++i)
            scan();
        machine.expectWater(true, false, false);

        // A change while the group is running must not mask its physical STOP.
        panelKeys[0][stopKey] = true;
        machine.volumes.configureScale({2, 4, 1}, true);
        scan();
        machine.volumes.configureScale({2, 5, 2, 180}, true);
        for (int i = 0; i < 2; ++i)
            scan();
        require(machine.events.groupOne == Event::CONTINUOUS, "active STOP must bypass stale dose lockout");
        machine.expectWater(false, false, false);
    }
}

void physicalTeaAndStopPriority()
{
    GpioMachine machine;
    panelTea = true;
    machine.tickPanel();
    require(machine.events.tea == ButtonEventType::BUTTON_PRESSED, "physical tea press must emit a tea event");
    machine.expectWater(false, false, true);
#if defined(BREWPILOT_MACHINE_RANCILIO_S27)
    expectLeds(0);
#endif
    for (int sample = 2; sample < 41; ++sample)
    {
        machine.tickPanel();
        require(machine.events.tea == ButtonEventType::BUTTON_NONE, "holding tea for less than two seconds must not emit another press");
        machine.expectWater(false, false, true);
    }
    machine.tickPanel();
    require(machine.state.programming.keypad() == ProgrammingTarget::TEA,
            "holding Tea for two seconds must arm Tea programming without any group hold");
    machine.expectWater(false, false, false);
    machine.tickPanel();
    machine.expectWater(false, false, false);
    releasePanel();
    machine.tickPanel();
    panelTea = true;
    machine.tickPanel();
    machine.expectWater(false, false, true);
    panelTea = false;
    machine.tickPanel(4100);
    machine.expectWater(false, false, true);
    panelTea = true;
    machine.tickPanel(0);
    machine.expectWater(false, false, false);
    require(machine.volumes.getTeaWaterSetting() == 4100 &&
                machine.state.programming.keypad() == ProgrammingTarget::NONE,
            "physical tea presses start learning and save only its duration");
    releasePanel();
    machine.tickPanel();

    panelKeys[0][0] = panelKeys[0][backflushKey] = true;
    machine.tickPanel();
    require(machine.events.groupOne == Event::AUTO_BACKFLUSH, "physical chord must start backflush");
    machine.expectWater(true, false, false);
    panelKeys[0][stopKey] = false;
    machine.tickPanel();
    panelKeys[0][stopKey] = true;
    machine.tickPanel();
    require(machine.events.groupOne == Event::CONTINUOUS, "physical stop must outrank the chord");
    machine.expectWater(false, false, false);
    panelKeys[0][0] = panelKeys[0][3] = false;
    machine.tickPanel();
    panelKeys[0][0] = panelKeys[0][3] = true;
    machine.tickPanel();
    machine.expectWater(false, false, false);
    require(machine.events.groupOne == Event::NONE, "held stop must block newly pressed chord keys");
    panelKeys[0][stopKey] = false;
    machine.tickPanel();
    machine.expectWater(false, false, false);
    releasePanel();
    machine.tickPanel();
    panelKeys[0][0] = panelKeys[0][backflushKey] = true;
    machine.tickPanel();
    machine.expectWater(true, false, false);
    releasePanel();
    machine.tickPanel(10000);
    machine.expectWater(false, false, false);
    panelKeys[0][stopKey] = true;
    machine.tickPanel();
    machine.tickPanel(5000);
    machine.expectWater(false, false, false);
}

void physicalLoopJitter()
{
    // No sample lands on the probe, long press or tea deadline.
    constexpr uint32_t intervals[] = {11, 13, 10, 14, 27, 12, 10};
    for (uint32_t start : {1u, UINT32_MAX - 40u})
    {
        GpioMachine machine;
        testMillis = start;
        testProbe = 1001;
        panelKeys[0][stopKey] = panelTea = true;
        machine.tickPanel(0);
        machine.expectWater(chordWindow == 0, false, true);
        panelTea = false;

        uint32_t elapsed = 0;
        for (int cycle = 0; cycle < 32; ++cycle)
            for (uint32_t interval : intervals)
            {
                const uint32_t previous = elapsed;
                elapsed += interval;
                machine.tickPanel(interval);
                const bool held = previous < 2000 && elapsed >= 2000;
                const bool started = previous < chordWindow && elapsed >= chordWindow;
                const auto press = started ? Event::CONTINUOUS : Event::NONE;
                require(machine.events.groupOne == (held ? Event::CONTINUOUS_HELD : press),
                        "STOP must emit Held once on the first scan at or after 2000 ms");
                if (elapsed < 2000)
                    require(testPins[pins::OUT_BOILER_VOLTAGE] == (elapsed < 50 ? HIGH : LOW),
                            "probe must switch off on the first scan past 50 ms");
                machine.expectWater(elapsed >= chordWindow && elapsed < 2000, false, elapsed < 3000, elapsed >= 50);
            }
    }
}

void physicalProlongedBoilerFilling()
{
    for (unsigned group = 0; group < panelGroups; ++group)
    {
        GpioMachine machine;
        testProbe = 1001;
        machine.tickPanel();
        machine.tickPanel();
        machine.expectWater(false, false, false, true);
        panelKeys[group][stopKey] = true;
        panelTea = true;
        machine.tickPanel(119999);
        if constexpr (chordWindow != 0)
            machine.tickPanel(chordWindow);
        machine.expectWater(group == 0, group == 1, true, true);
        machine.tickPanel(1);
        machine.expectWater(group == 0, group == 1, true, true);
        releasePanel();
        machine.tickPanel();
        machine.expectWater(group == 0, group == 1, true, true);
        testProbe = 0;
        machine.tickPanel(2001);
        machine.tickPanel(50);
        machine.expectWater(group == 0, group == 1, true, true);
        machine.tickPanel(2001);
        machine.tickPanel(50);
        machine.expectWater(group == 0, group == 1, false);
        panelKeys[group][stopKey] = true;
        machine.tickPanel();
        machine.expectWater(false, false, false);
    }
}

void physicalGroupProgramming()
{
    const unsigned oldTargets[] = {5, 8, 11, 14};
    for (unsigned group = 0; group < panelGroups; ++group)
        for (unsigned key = 0; key < 4; ++key)
        {
            GpioMachine machine;
            machine.selectFromPanel(group);
            const auto owner = group == 0 ? ProgrammingTarget::GROUP_ONE : ProgrammingTarget::GROUP_TWO;
            panelTea = true;
            for (int sample = 1; sample <= 41; ++sample)
                machine.tickPanel();
            require(machine.events.tea == ButtonEventType::BUTTON_HELD && machine.state.programming.keypad() == owner,
                    "physical Tea hold cannot steal an armed group session");
            releasePanel();
            machine.tickPanel(1050);
            machine.expectWater(false, false, false);
            if (panelGroups == 2)
            {
                const unsigned other = 1 - group;
                panelKeys[other][stopKey] = true;
                for (int sample = 1; sample <= 41; ++sample)
                    machine.tickPanel();
                require(machine.state.programming.keypad() == owner,
                        "physical Continuous hold on the other panel cannot steal programming");
                machine.expectWater(other == 0, other == 1, false);
                releasePanel();
                machine.tickPanel();
                panelKeys[other][stopKey] = true;
                machine.tickPanel();
                machine.expectWater(false, false, false);
                releasePanel();
                machine.tickPanel();
            }
            panelKeys[group][key] = true;
            machine.tickPanel();
            machine.expectWater(group == 0, group == 1, false);
            releasePanel();
            machine.tickPanel();
            // Four minutes with flow, never a 15 s gap. A single burst followed by silence must abort.
            for (int interval = 0; interval < 24; ++interval)
            {
                if constexpr (machineConfig.hasFlowMeters)
                    machine.pulses(group + 1, 1);
                machine.tickPanel(10000);
            }
            machine.expectWater(group == 0, group == 1, false);
            panelKeys[group][stopKey] = true;
            machine.tickPanel();
            machine.expectWater(false, false, false);
            require(machine.state.programming.keypad() == ProgrammingTarget::NONE,
                    "only the selected panel's Continuous ends its programming session");
            for (unsigned dose = 0; dose < 4; ++dose)
            {
                unsigned expected = oldTargets[dose];
                if (machineConfig.hasFlowMeters && dose == key)
                    expected = 24;
                require(machine.volumes.getFlowMeterSetting(panelEvents[dose]) == expected,
                        "physical programming updates only the selected shared dose; no pulses preserve the old value");
            }
        }
}

void physicalTeaProgrammingWithMissingOrShortDuration()
{
    for (uint32_t duration : {0u, 1000u})
    {
        GpioMachine machine(duration);
        machine.selectTeaFromPanel();
        panelTea = true;
        machine.tickPanel();
        machine.expectWater(false, false, true);
        releasePanel();
        machine.tickPanel(2300);
        panelTea = true;
        machine.tickPanel(0);
        machine.expectWater(false, false, false);
        require(machine.volumes.getTeaWaterSetting() == 2300 && machine.state.programming.keypad() == ProgrammingTarget::NONE,
                "physical Tea hold can program an unset duration or one shorter than the hold threshold");
    }
}

void mixedPanelSessions()
{
    GpioMachine machine;
    // One machine and one real decoder throughout: later sessions must not
    // inherit held keys, programming ownership, tea timers or backflush phases.
    for (int session = 0; session < 24; ++session)
    {
        if (session % 3 == 0)
        {
            const unsigned key = (session / 3) % 4;
            panelKeys[0][key] = true;
            if (panelGroups == 2)
                panelKeys[1][(key + 1) % 4] = true;
            panelTea = true;
            machine.tickPanel();
            if (key == 0 && chordWindow)
                machine.tickPanel(chordWindow);
            machine.expectWater(true, panelGroups == 2, true);
            releasePanel();
            machine.tickPanel();
            panelKeys[0][stopKey] = true;
            machine.tickPanel();
            machine.expectWater(false, panelGroups == 2, true);
            if (panelGroups == 2)
                panelKeys[1][stopKey] = true;
            panelTea = true;
            machine.tickPanel();
            machine.expectWater(false, false, false);
        }
        else if (session % 3 == 1)
        {
            panelKeys[0][0] = panelKeys[0][backflushKey] = true;
            if (panelGroups == 2)
                panelKeys[1][stopKey] = true;
            machine.tickPanel();
            machine.expectWater(true, panelGroups == 2, false);
            releasePanel();
            machine.tickPanel();
            panelKeys[0][stopKey] = true;
            if (panelGroups == 2)
                panelKeys[1][stopKey] = true;
            machine.tickPanel();
            machine.expectWater(false, false, false);
        }
        else
        {
            machine.selectTeaFromPanel();
            panelTea = true;
            machine.tickPanel();
            machine.expectWater(false, false, true);
            require(machine.state.programming.keypad() == ProgrammingTarget::TEA, "physical tea must own learning");
            panelTea = false;
            const uint32_t learned = 4100 + session * 7;
            machine.tickPanel(learned - 50);
            machine.expectWater(false, false, true);
            panelTea = true;
            machine.tickPanel();
            machine.expectWater(false, false, false);
            require(machine.volumes.getTeaWaterSetting() == learned &&
                        machine.state.programming.keypad() == ProgrammingTarget::NONE,
                    "physical tea learning must save only this session's elapsed time and release ownership");
        }
        releasePanel();
        machine.tickPanel();
        machine.expectWater(false, false, false);
        require(machine.state.programming.keypad() == ProgrammingTarget::NONE, "mixed session must finish without stale programming");
        require(machine.volumes.getFlowMeterSetting(Event::LEFT_SINGLE_ESPRESSO) == 5 &&
                    machine.volumes.getFlowMeterSetting(Event::RIGHT_DOUBLE_ESPRESSO) == 14,
                "mixed drinks and tea learning must preserve group settings");
    }
}
} // namespace

void physicalKeysRequireSettledRelease()
{
    for (bool afterUpdate : {false, true})
    {
        PanelDecoder decoder;
        GpioMachine machine(decoder);
        const auto run = [&](int passes) {
            while (passes--)
            {
                machine.scanPanel();
                testMillis += 10;
            }
        };

        if (afterUpdate)
        {
            run(3); // Unlock normally before entering OTA.
            machine.state.updatingFirmware = true;
            run(3);
        }
        testMillis = UINT32_MAX - 85;
        panelKeys[0][1] = true; // A dose key without the S27 backflush chord delay.
        run(1);
        machine.state.updatingFirmware = false;
        releasePanel();
        run(1);
        panelKeys[0][1] = true;
        for (int scan = 0; scan < 6; ++scan)
        {
            run(1); // Let the bounced press debounce through the real GPIO scan.
            require(testPins[4] == outputOff && testPins[5] == outputOff,
                    afterUpdate ? "a one-scan release after OTA must not energize the group valve or pump" :
                                  "a one-scan release at boot must not energize the group valve or pump");
        }

        releasePanel();
        run(3); // Exactly 20 ms of all keys up, across millis() rollover.
        machine.expectWater(false, false, false);
        panelKeys[0][1] = true;
        run(3);
        machine.expectWater(true, false, false);
    }
}

void physicalKeysWaitForReleaseAfterUpdate()
{
    GpioMachine machine;
    machine.state.updatingFirmware = true;
    panelKeys[0][0] = true; // The S27 starts a solitary dose key on release, after its chord window.
    panelTea = true;
    machine.tickPanel();
    machine.state.updatingFirmware = false;
    machine.tickPanel();
    releasePanel();
    for (int sample = 0; sample < 5; ++sample)
        machine.tickPanel();
    machine.expectWater(false, false, false);
    require(machine.state.programming.keypad() == ProgrammingTarget::NONE,
            "keys pressed during an update act neither during nor after it");

    panelKeys[0][0] = true;
    machine.tickPanel();
    if (chordWindow)
        machine.tickPanel(chordWindow);
    machine.expectWater(true, false, false);
}

void timedDoseFromPanel()
{
    GpioMachine m;
    m.history.load(m.preferences);
    require(m.volumes.dose.setName(1, "House", false) == 0, "name a shared dose");
    const auto pulseSettings = m.volumes.dose.settings();
    const auto writes = testBlobWrites;
    require(m.volumes.dose.setMode(DoseMode::Timed, false, false) == 3 &&
                m.volumes.dose.settings() == pulseSettings && testBlobWrites == writes,
            "unconfirmed Timed cannot clear the existing doses");
    require(m.volumes.dose.setMode(DoseMode::Timed, true, false) == 0 &&
                m.volumes.dose.settings().targets == DoseValues{} && m.volumes.dose.settings().names == pulseSettings.names,
            "confirmed Timed clears targets and keeps names");

    panelKeys[0][1] = true;
    m.tickPanel();
    m.expectWater(false, false, false);
    releasePanel();
    m.tickPanel();

    m.selectFromPanel();
    m.tickPanel(70000); // No timeout while waiting for a selection.
    panelKeys[0][1] = true;
    m.tickPanel();
    m.expectWater(true, false, false);
    releasePanel();
    m.tickPanel(18000);
    require(!m.handler.snapshot().one.noFlow, "timed learning needs no pulses");
    panelKeys[0][stopKey] = true;
    m.tickPanel(31);
    m.expectWater(false, false, false);
    require(m.volumes.dose.settings().targets == DoseValues{0, 18031, 0, 0} && !m.state.programming.busy(),
            "learn only the selected dose's valve-open time, then exit programming");
    m.tickPanel(2100);
    m.expectWater(false, false, false);
    require(!m.state.programming.busy(), "holding the learning STOP cannot reenter programming");
    releasePanel();
    m.tickPanel();

    const auto savedSettings = m.volumes.dose.settings();
    const auto savedWrites = testBlobWrites;
    require(m.volumes.dose.setMode(DoseMode::Timed, true, false) == 0 && testBlobWrites == savedWrites,
            "reselecting Timed leaves the learned target in place");
    require(testBlobs.at("DOSE_CFG").compare(4, 4, "\x02\0\0\0", 4) == 0, "Timed still uses mode 2 in the persisted record");
    scale::Request scaleSettings{1, 1, 2, 180, 0, 104, 1, 240, 0, 224, 1};
    m.volumes.configureScale(scaleSettings, false);
    require(m.volumes.scaleStatus()[2] == 3, "legacy weight fields cannot overwrite durations even with the same mode byte");
    scaleSettings[1] = 2;
    scaleSettings[2] = 0;
    m.volumes.configureScale(scaleSettings, false);
    require(m.volumes.scaleStatus()[2] == 3 && m.volumes.scaleStatus()[3] == 2, "legacy scale settings cannot change Timed");
    m.volumes.configureDoses({1, 1, 22}, false);
    require(m.volumes.doseStatus()[2] == 3 && m.volumes.doseStatus()[5] == 0 && m.volumes.doseStatus()[7] == 0 &&
                m.volumes.setDose(1, 22, false) == 3 && m.volumes.dose.setWeightTarget(1, 180, false) == 3 &&
                m.volumes.dose.setMode(DoseMode::BrewByWeight, false, false) == 3 && m.volumes.dose.settings() == savedSettings,
            "legacy pulse and weight commands cannot read milliseconds as pulses or edit Timed");

    VolumetricsHelper reboot{m.preferences};
    reboot.setup();
    require(reboot.dose.ready() && reboot.dose.settings() == savedSettings,
            "reloading restores Timed and its target together");
    for (int group : activeGroups)
    {
        // Keep the preset open at 18030 ms, then cross the low 32-bit rollover at its deadline.
        testMillis = UINT32_MAX - 18030;
        panelKeys[group - 1][1] = true;
        m.tickPanel(0);
        m.expectWater(group == 1, group == 2, false);
        releasePanel();
        if (group == 1)
            m.pulses(group, 20000); // More pulses than the numerical target must not shorten the shot.
        m.tickPanel(18030);
        m.expectWater(group == 1, group == 2, false);
        const auto status = m.handler.snapshot();
        const auto head = group == 1 ? status.one : status.two;
        require(head.target == 0 && !head.noFlow, "timed telemetry never reports a pulse target or a no-flow warning");
        testTimerEpochMs = int64_t(UINT32_MAX) + 1;
        m.tickPanel(1);
        m.expectWater(false, false, false);
        testTimerEpochMs = 0;
        m.tickPanel();
    }

    panelKeys[0][1] = true;
    m.tickPanel();
    m.expectWater(true, false, false);
    releasePanel();
    m.tickPanel();
    panelKeys[0][stopKey] = true;
    m.tickPanel(5000);
    m.expectWater(false, false, false);
    m.tickPanel(2100);
    m.expectWater(false, false, false);
    const auto &history = m.history.entries();
    const auto &shot = history.records[shots::newest(history) % shots::capacity];
    require(!m.state.programming.busy() && shot.outcome == uint8_t(shots::Outcome::Stopped) && shot.targetPulses == 0 &&
                m.handler.usageCounters().values().groups[0][size_t(usage::Group::Interrupted)] == 1,
            "holding STOP interrupts the running preset once, without starting another pour or entering programming");
}

void timedValveWindow()
{
    StateMachineFixture m;
    m.history.load(m.preferences);
    require(m.volumes.dose.setMode(DoseMode::Timed, true, false) == 0, "select Timed");
    uint32_t expected = 0;
    constexpr uint64_t limit = UINT32_MAX;
    for (const uint64_t duration : std::array<uint64_t, 4>{7123, 0, limit, limit + 7})
    {
        m.selectProgramming();
        m.events.groupOne = Event::LEFT_SINGLE_ESPRESSO;
        m.handler.handleState();
        testMillis += 79; // Deciding to pour is not the start of dispensing.
        m.handler.applyOutputs(m.actor);

        const uint32_t tail = duration == 0 ? 0 : 41;
        const uint64_t stopAt = uint64_t(testMillis) + duration - tail;
        testTimerEpochMs = int64_t(stopAt & ~uint64_t(UINT32_MAX));
        testMillis = uint32_t(stopAt);
        m.events.groupOne = Event::CONTINUOUS;
        m.handler.handleState();
        const auto closedAt = stopAt + tail;
        testTimerEpochMs = int64_t(closedAt & ~uint64_t(UINT32_MAX));
        testMillis = uint32_t(closedAt);
        m.handler.applyOutputs(m.actor);
        m.save();
        testTimerEpochMs = 0;
        if (duration && duration <= UINT32_MAX)
            expected = uint32_t(duration);
        require(m.volumes.dose.settings().targets == DoseValues{expected, 0, 0, 0} && !m.state.programming.busy(),
                "learn to the applied closing frame; zero and unrepresentable results keep the previous target");
    }

    // The longest representable preset must close and record a shot even when sampled after its cutoff.
    const auto &history = m.history.entries();
    const auto previousShot = shots::newest(history);
    m.tick(Event::LEFT_SINGLE_ESPRESSO, Event::NONE, false, 0);
    const uint64_t cutoff = uint64_t(testMillis) + UINT32_MAX;
    testTimerEpochMs = int64_t((cutoff - 1) & ~uint64_t(UINT32_MAX));
    testMillis = uint32_t(cutoff - 1);
    m.tick(Event::NONE, Event::NONE, false, 0);
    require(m.state.groupOne.open(), "the maximum dose stays open until its own cutoff");
    m.tick(Event::NONE, Event::NONE, false, 2);
    testTimerEpochMs = 0;
    const auto &shot = history.records[shots::newest(history) % shots::capacity];
    require(!m.state.groupOne.open() && shot.seq > previousShot && shot.outcome == uint8_t(shots::Outcome::Target) &&
                shot.durationTenths == UINT16_MAX,
            "a late loop pass closes the valve; history saturates instead of wrapping the duration");
}

void presetKeepsModeAtStart()
{
    constexpr auto dose = Event::LEFT_SINGLE_ESPRESSO;
    constexpr uint32_t duration = 18031;
    for (const auto mode : {DoseMode::Volumetric, DoseMode::Timed})
    {
        StateMachineFixture m;
        m.history.load(m.preferences);
        const bool timed = mode == DoseMode::Timed;
        if (timed)
        {
            require(m.volumes.dose.setMode(mode, true, false) == 0, "select Timed");
            m.selectProgramming();
            m.tick(dose);
            m.tick(Event::CONTINUOUS, Event::NONE, false, duration);
        }
        else
            require(m.volumes.writeFlowMeterSetting(dose, 7), "seed a seven-pulse preset");

        m.tick(dose);
        require(m.state.outputs().one, "the preset opens before the mode changes");
        const auto next = timed ? DoseMode::Volumetric : DoseMode::Timed;
        require(m.volumes.dose.setMode(next, true, m.state.backflushSettingBusy()) == 1,
                "normal admission still refuses a busy mode change");
        // Bypass busy admission at the internal test seam to exercise the running shot's snapshot.
        require(m.volumes.dose.setMode(next, true, false) == 0 && m.volumes.dose.settings().targets == DoseValues{},
                "the confirmed change clears the shared targets");
        m.pulses(1, timed ? duration + 1 : 6);
        m.tick(Event::NONE, Event::NONE, false, duration - 1);
        const auto head = m.handler.snapshot().one;
        require(m.state.outputs().one && head.target == (timed ? 0u : 7u) && head.noFlow == !timed,
                "the active preset keeps its cutoff, telemetry unit and no-flow policy");
        if (!timed)
            m.pulses(1, 3);
        m.tick(Event::NONE, Event::NONE, false, 1);
        const auto &history = m.history.entries();
        const auto &shot = history.records[shots::newest(history) % shots::capacity];
        require(!m.state.outputs().one && shot.outcome == uint8_t(shots::Outcome::Target) &&
                    shot.targetPulses == (timed ? 0u : 7u) && shot.pulses == (timed ? duration + 1 : 9u),
                "the preset closes and records the original target unit after the mode change");
    }
}

void failedTimedSaveKeepsPreviousDose()
{
    StateMachineFixture m;
    constexpr auto dose = Event::LEFT_SINGLE_ESPRESSO;
    require(m.volumes.dose.setMode(DoseMode::Timed, true, false) == 0, "select Timed");
    m.selectProgramming();
    m.tick(dose);
    m.tick(Event::CONTINUOUS, Event::NONE, false, 3217);
    const DoseSettings previous{DoseMode::Timed, {3217, 0, 0, 0}};
    require(m.volumes.dose.settings() == previous, "save the original duration");

    m.selectProgramming();
    m.tick(dose);
    testFailWriteKey = "DOSE_CFG";
    m.tick(Event::CONTINUOUS, Event::NONE, false, 6543);
    testFailWriteKey.clear();
    VolumetricsHelper reboot{m.preferences};
    reboot.setup();
    require(!m.state.outputs().one && !m.state.programming.busy() && m.volumes.dose.ready() &&
                m.volumes.dose.settings() == previous && reboot.dose.settings() == previous,
            "a rejected timed write exits programming and preserves the prior target in RAM and flash");
}

#if GROUP_TWO_ACTIVE
void timedRelearnWhileOtherGroupPours()
{
    StateMachineFixture m;
    constexpr auto dose = Event::LEFT_SINGLE_ESPRESSO;
    constexpr uint32_t original = 9000;
    constexpr uint32_t replacement = 1300;
    require(m.volumes.dose.setMode(DoseMode::Timed, true, false) == 0, "select Timed");
    m.selectProgramming();
    m.tick(dose);
    m.tick(Event::CONTINUOUS, Event::NONE, false, original);

    m.tick(dose);
    const auto opened = millis();
    m.selectProgramming(2);
    m.tick(Event::NONE, dose);
    require(m.state.outputs().one && m.state.outputs().two, "group two learns the same key while group one pours");
    m.tick(Event::NONE, Event::CONTINUOUS, false, replacement);
    require(m.state.outputs().one && !m.state.outputs().two && m.state.programming.busy() &&
                m.state.programming.keypad() == ProgrammingTarget::NONE && m.volumes.dose.settings().targets[0] == original &&
                m.volumes.dose.setMode(DoseMode::Volumetric, true, false) == 1,
            "the pending save holds programming through concurrent dispensing and blocks even a confirmed mode change");

    m.tick(Event::NONE, Event::NONE, false, original - 1 - (millis() - opened));
    require(m.state.outputs().one, "group one stays open until the original cutoff");
    m.tick(Event::NONE, Event::NONE, false, 1);
    require(!m.state.outputs().one && !m.state.programming.busy() && m.volumes.dose.settings().targets[0] == replacement,
            "the pending duration commits only after the running preset ends");
    m.tick(dose, dose);
    m.tick(Event::NONE, Event::NONE, false, replacement - 1);
    require(m.state.outputs().one && m.state.outputs().two, "the new duration applies to subsequent starts on both groups");
    m.tick(Event::NONE, Event::NONE, false, 1);
    require(!m.state.outputs().groupOpen(), "both groups reach the new cutoff");
}
#endif

// Unlike tickPanel(), one pass of the real 10 ms loop with no settling beforehand.
void keyDebounce()
{
    GpioMachine machine;
    machine.tickPanel();
    auto loop = [&](bool tea, int passes = 1) {
        panelTea = tea;
        while (passes--)
        {
            testMillis += 10;
            machine.scanPanel();
        }
    };
    loop(true);
    loop(false, 5);
    machine.expectWater(false, false, false); // A spike seen by one read is no press.
    loop(true, 2);
    machine.expectWater(false, false, false); // 10 ms after the first read is too early.
    loop(true);
    machine.expectWater(false, false, true); // 20 ms of the same level is a press.
    loop(false);
    loop(true, 5);
    machine.expectWater(false, false, true); // A contact that opens for one read is still held.
    loop(false);
    loop(true); // A release that bounces must not count as the press that stops tea.
    loop(false, 5);
    machine.expectWater(false, false, true);
    loop(true, 3);
    machine.expectWater(false, false, false); // A real second press still stops it.
    loop(false, 3);
}

void physicalTeaEditDuringContact()
{
    for (uint32_t oldDuration : {0u, 1000u})
    {
        PanelDecoder decoder;
        GpioMachine machine(decoder, oldDuration);
        const auto scan = [&](uint32_t elapsed) {
            testMillis += elapsed;
            machine.scanPanel();
        };
        scan(0);
        scan(20);
        panelTea = true;
        scan(10); // First raw contact precedes the settings write in this pass.
        require(machine.volumes.writeTeaWaterSetting(5100), "edit Tea while its contact is debouncing");
        scan(20);
        machine.expectWater(false, false, false);
        panelTea = false;
        scan(10);
        panelTea = true;
        scan(10); // Bounce does not release ownership of the first contact.
        scan(2000);
        require(!machine.state.programming.busy(), "a held contact older than the edit cannot arm programming");

        panelTea = false;
        scan(10);
        scan(20);
        require(machine.volumes.writeTeaWaterSetting(6100), "edit Tea with its contact fully released");
        panelTea = true; // No intervening idle scan: this contact still belongs to the new setting.
        scan(10);
        scan(20);
        machine.expectWater(false, false, true);
        panelTea = false;
        scan(10);
        scan(20);
        panelTea = true;
        scan(10);
        scan(20);
        machine.expectWater(false, false, false);
        scan(2000);
        require(!machine.state.programming.busy(), "holding the Stop contact must not arm programming");
    }
}

void runInputOutputTests()
{
    physicalKeysRequireSettledRelease();
#if defined(BREWPILOT_MACHINE_LA_CIMBALI_M29_SELECT)
    physicalM29MatrixDecoding();
    physicalM29ScanDrive();
#else
    physicalS27Leds();
#endif
    keyDebounce();
    physicalDoseButtons();
    scaleRelayInterlock();
    contactsAcrossSave();
    contactsAcrossCalibrationArm();
    physicalDoseSettingChanges();
    physicalDoseIntentChanges();
    physicalTeaEditDuringContact();
    physicalTeaAndStopPriority();
    physicalLoopJitter();
    timedDoseFromPanel();
    timedValveWindow();
    presetKeepsModeAtStart();
    failedTimedSaveKeepsPreviousDose();
#if GROUP_TWO_ACTIVE
    timedRelearnWhileOtherGroupPours();
#endif
    physicalProlongedBoilerFilling();
    physicalGroupProgramming();
    physicalTeaProgrammingWithMissingOrShortDuration();
    mixedPanelSessions();
    physicalKeysWaitForReleaseAfterUpdate();
    std::cout << "PASS: physical GPIO panels, input-to-output doses/tea/STOP/prolonged boiler filling and 24 mixed sessions\n";
}
