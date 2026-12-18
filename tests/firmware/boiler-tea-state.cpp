#include "StateMachineFixture.h"
#include "Scenarios.h"

namespace
{
struct BoilerTest : StateMachineFixture
{
    BoilerStateHandler boiler{state.isFillingBoiler, state.boilerFillFault};

    BoilerTest() { boiler.setup(); }

    void step(uint32_t elapsed = 0)
    {
        testMillis += elapsed;
        boiler.handleState();
        actor.loop();
        require(testPins[pins::RELAY_BOILER_FILL] ==
                    ((state.isFillingBoiler != machineConfig.relayConfig.boilerFillInverted) ? HIGH : LOW),
                "fill valve must reflect filling state with configured polarity");
        require(testPins[pins::RELAY_PUMP] ==
                    ((state.isFillingBoiler != machineConfig.relayConfig.pumpInverted) ? HIGH : LOW),
                "pump must reflect filling state with configured polarity");
    }

    void sample(uint16_t probe, uint32_t elapsed = 2001)
    {
        testProbe = probe;
        step(elapsed);
        require(testPins[pins::OUT_BOILER_VOLTAGE] == HIGH,
                "probe voltage must be enabled before sampling");
        step(50);
        require(testPins[pins::OUT_BOILER_VOLTAGE] == LOW,
                "probe voltage must be disabled after sampling");
    }
};
} // namespace

void boilerSamplingAndOverfill()
{
    BoilerTest machine;
    require(testPins[pins::OUT_BOILER_VOLTAGE] == LOW, "setup must disable probe voltage");
    testProbe = 1001;
    machine.step();
    require(testPins[pins::OUT_BOILER_VOLTAGE] == HIGH && !machine.state.isFillingBoiler,
            "initial dry probe must settle without starting filling");
    machine.step(10);
    machine.step(39);
    require(testPins[pins::OUT_BOILER_VOLTAGE] == HIGH && !machine.state.isFillingBoiler,
            "probe must still be settling at 49ms");
    testProbe = 1000;
    machine.step(1);
    require(!machine.state.isFillingBoiler, "1000 is full; sample must use settled reading");
    testProbe = 1001;
    machine.step(2000);
    require(testPins[pins::OUT_BOILER_VOLTAGE] == LOW && !machine.state.isFillingBoiler,
            "exactly 2000ms must not prepare a new sample");
    machine.step(1);
    require(testPins[pins::OUT_BOILER_VOLTAGE] == HIGH && !machine.state.isFillingBoiler,
            "2001ms must prepare but not sample the dry probe");
    machine.step(50);
    require(machine.state.isFillingBoiler, "1001 is dry and must start filling");
    machine.sample(1001);
    require(machine.state.isFillingBoiler, "still-dry boiler must keep filling");
    machine.sample(1000);
    require(machine.state.isFillingBoiler, "first full sample must enter intentional overfill");
    machine.step(2000);
    require(machine.state.isFillingBoiler && testPins[pins::OUT_BOILER_VOLTAGE] == LOW,
            "overfill must still run at exactly 2000ms");
    machine.sample(1001, 1);
    require(!machine.state.isFillingBoiler,
            "overfill must stop even when its sample is dry");
    machine.sample(1001);
    require(machine.state.isFillingBoiler, "dry sample after overfill must restart filling");
}

namespace
{
// The same event on every group this machine has.
std::pair<Event, Event> onGroups(Event event)
{
    return {machineConfig.groupOneActive ? event : Event::NONE, machineConfig.groupTwoActive ? event : Event::NONE};
}

bool relayOn(uint8_t pin, bool inverted)
{
    return testPins[pin] == (inverted ? LOW : HIGH);
}
} // namespace

namespace
{
constexpr uint32_t fillLimit = 120000;

struct LogCapture
{
    std::string text;
    LogCapture() { testLogSink = &text; }
    ~LogCapture() { testLogSink = nullptr; }
    bool has(const char *needle) const { return text.find(needle) != std::string::npos; }
};
} // namespace

void boilerFillLimit()
{
    require(machineConfig.boilerFillLimitMs == fillLimit, "a boiler fill may run for 120 s");
    for (uint32_t start : {1u, 0xfffff000u, UINT32_MAX - 20u})
    {
        // A probe stuck dry: the fill ends at exactly 120 s and never starts again.
        BoilerTest machine;
        LogCapture log;
        testMillis = start;
        machine.sample(1001, 0);
        require(machine.state.isFillingBoiler, "a dry probe starts the fill");
        const uint32_t began = testMillis;
        for (uint32_t elapsed : {50u, 60000u, fillLimit - 1})
        {
            testMillis = uint32_t(began + elapsed);
            machine.step();
            require(machine.state.isFillingBoiler && !machine.state.boilerFillFault && !log.has("Fill fault"),
                    "the fill runs until 119999 ms, including across clock rollover");
        }
        testMillis = uint32_t(began + fillLimit);
        machine.step();
        require(!machine.state.isFillingBoiler && machine.state.boilerFillFault &&
                    testPins[pins::OUT_BOILER_VOLTAGE] == LOW,
                "the fill stops at exactly 120000 ms and latches the fault");
        require(log.has("[BOILER] [loopTask] Fill fault"), "the fault is logged");
        for (uint16_t probe : {1001, 0, 1001})
            for (int sample = 0; sample < 4; ++sample)
            {
                testProbe = probe;
                machine.step(2001);
                machine.step(50);
                require(!machine.state.isFillingBoiler && machine.state.boilerFillFault,
                        "a latched fault never fills again, whatever the probe reads");
                require(testPins[pins::OUT_BOILER_VOLTAGE] == LOW, "the probe stays unpowered after the fault");
            }
    }

    // A probe that reads full just before the limit ends the fill normally: the overfill after it does not count.
    {
        BoilerTest late;
        late.sample(1001, 0);
        const uint32_t start = testMillis;
        testMillis = start + fillLimit - 1000 - 2001;
        late.sample(1000);
        require(late.state.isFillingBoiler && testMillis == start + fillLimit - 1000 + 50,
                "the probe reads full 1 s before the limit and the overfill begins");
        late.step(2001);
        late.step(50);
        require(!late.state.isFillingBoiler && !late.state.boilerFillFault,
                "the overfill ends the fill normally, past the limit, without a fault");
    }

    // The limit counts one continuous fill, not the time since the first one.
    BoilerTest machine;
    machine.sample(1001, 0);
    uint32_t began = testMillis;
    testMillis = began + fillLimit - 22001;
    machine.sample(1000);
    machine.sample(1000);
    require(!machine.state.isFillingBoiler && !machine.state.boilerFillFault, "a normal fill ends without a fault");
    machine.sample(1001);
    require(machine.state.isFillingBoiler, "the next dry reading starts a new fill");
    began = testMillis;
    testMillis = began + fillLimit - 1;
    machine.step();
    require(machine.state.isFillingBoiler && !machine.state.boilerFillFault,
            "the second fill has its own 120 s, more than 120 s after the first began");
    testMillis = began + fillLimit;
    machine.step();
    require(!machine.state.isFillingBoiler && machine.state.boilerFillFault, "the second fill ends at its own limit");
}

void boilerFaultKeepsMachineUsable()
{
    StateMachineFixture machine;
    auto frame = [&] { return telemetry::encode(machine.handler.snapshot(), 0); };
    machine.volumes.writeTeaWaterSetting(3000);
    require(!(frame()[4] & 0x80), "no fault is reported while the boiler fills normally");
    testProbe = 1001;
    machine.tick();
    machine.tick();
    require(machine.state.isFillingBoiler && !machine.handler.snapshot().boilerFault, "the boiler is filling");
    const uint32_t began = testMillis;
    testMillis = began + fillLimit - 1;
    machine.tick(Event::NONE, Event::NONE, false, 0, true);
    machine.tick(Event::NONE, Event::NONE, true, 0);
    require(machine.state.isFillingBoiler && frame()[4] == 3 && machine.state.isExtractingTeaWater,
            "no fault at 119999 ms, and a tea being programmed runs");
    machine.tick(Event::NONE, Event::NONE, false, 1);
    require(!machine.state.isFillingBoiler && machine.state.boilerFillFault && frame()[4] == 0x80,
            "the fault is bit 7 of byte 4 of the status packet");
    require(!machine.state.isExtractingTeaWater && machine.volumes.getTeaWaterSetting() == 3000,
            "the fault stops a running tea and its programming without saving: the boiler cannot refill");
    require(!relayOn(pins::RELAY_BOILER_FILL, machineConfig.relayConfig.boilerFillInverted) &&
                !relayOn(pins::RELAY_PUMP, machineConfig.relayConfig.pumpInverted),
            "the fill valve closes and the pump stops");
    require(!machine.handler.readyForFirmwareUpdate(), "a boiler that never filled is not confirmed full");

#if defined(BREWPILOT_MACHINE_RANCILIO_S27)
    const int leds[] = {33, 32, 19, 13, 14};
    auto atPhase = [&](uint32_t phase, Event one = Event::NONE) {
        testMillis = (testMillis / 1000 + 1) * 1000 + phase;
        machine.tick(one, Event::NONE, false, 0);
    };
    auto lit = [&](bool expected) {
        for (int pin : leds)
            if ((testPins[pin] == LOW) != expected)
                return false;
        return true;
    };
    atPhase(0);
    require(lit(true), "all five LEDs light at the start of a blink");
    atPhase(499);
    require(lit(true), "they stay lit for the first half second");
    atPhase(500);
    require(lit(false), "they go out for the second half second");
    atPhase(999);
    require(lit(false), "they stay dark until the next second");
    atPhase(0, Event::CONTINUOUS);
    require(machine.state.groupOneIsExtracting && testPins[14] == LOW && testPins[33] == HIGH &&
                testPins[32] == HIGH && testPins[19] == HIGH && testPins[13] == HIGH,
            "a running drink shows only its own LED, not the fault blink");
    atPhase(500, Event::CONTINUOUS);
    require(!machine.state.groupOneIsExtracting && lit(false), "STOP ends the drink; the blink resumes in its dark phase");
    atPhase(0);
    require(lit(true), "an idle group blinks again after the drink");
    machine.selectProgramming();
    atPhase(100);
    require(testPins[14] == LOW && testPins[33] == HIGH && testPins[32] == HIGH && testPins[19] == HIGH &&
                testPins[13] == HIGH,
            "programming selection keeps its own LED pattern");
    machine.tick(Event::CONTINUOUS);
#endif

    // The machine still makes coffee. The boiler fill and tea stay off.
    auto [one, two] = onGroups(Event::CONTINUOUS);
    machine.tick(one, two);
    require((machine.state.groupOneIsExtracting || machine.state.groupTwoIsExtracting) &&
                relayOn(pins::RELAY_PUMP, machineConfig.relayConfig.pumpInverted) &&
                !relayOn(pins::RELAY_BOILER_FILL, machineConfig.relayConfig.boilerFillInverted),
            "a group drink runs with the pump while the boiler fill stays off");
    machine.tick(one, two);
    machine.tick(Event::NONE, Event::NONE, true);
    require(!machine.state.isExtractingTeaWater, "tea does not start after the fault");
    machine.tick(Event::NONE, Event::NONE, false, 50, true);
    require(machine.state.programmingTarget == ProgrammingTarget::NONE, "nor does tea programming");
    machine.selectProgramming(activeGroups[0]);
    require(frame()[4] == 0x81, "the programming target keeps the low bits beside the fault bit");
    machine.tick(activeGroups[0] == 1 ? Event::CONTINUOUS : Event::NONE,
                 activeGroups[0] == 2 ? Event::CONTINUOUS : Event::NONE);
    testProbe = 0;
    for (int i = 0; i < 10; ++i)
        machine.tick(Event::NONE, Event::NONE, false, 2001);
    require(machine.state.boilerFillFault && !machine.state.isFillingBoiler, "the fault survives until the machine restarts");
}

void firmwareUpdateNeedsSettledMachine()
{
    StateMachineFixture machine;
    auto ready = [&] { return machine.handler.readyForFirmwareUpdate(); };
    require(!ready(), "a boiler not yet measured is not confirmed full");
    machine.tick(); // Powers the probe; the fixture's probe reads full.
    require(!ready(), "a powered but unread probe is not confirmed full");
    machine.tick();
    require(ready(), "an idle machine with a boiler read as full is settled");

    auto [one, two] = onGroups(Event::CONTINUOUS);
    machine.tick(one, two);
    require(!ready(), "a running drink blocks an update");
    machine.tick(one, two);
    require(ready(), "stopping the drink settles the machine again");

    machine.volumes.writeTeaWaterSetting(60000);
    machine.tick(Event::NONE, Event::NONE, true);
    require(!ready(), "running tea blocks an update");
    machine.tick(Event::NONE, Event::NONE, true);
    require(ready(), "stopping tea settles the machine again");

    testProbe = 1001;
    machine.tick(Event::NONE, Event::NONE, false, 2001);
    machine.tick();
    require(machine.state.isFillingBoiler && !ready(), "filling blocks an update");
    testProbe = 0;
    machine.tick(Event::NONE, Event::NONE, false, 2001);
    machine.tick();
    require(machine.state.isFillingBoiler && !ready(), "the overfill after a full reading still blocks an update");
    machine.tick(Event::NONE, Event::NONE, false, 2001);
    machine.tick();
    require(!machine.state.isFillingBoiler && ready(), "a refilled boiler settles the machine again");

    for (auto *reserved : {&machine.state.groupOneActiveButton, &machine.state.groupTwoActiveButton})
    {
        *reserved = Event::LEFT_SINGLE_ESPRESSO; // Reserved for a dose without water yet, e.g. waiting for the scale.
        require(!ready(), "a group reserved for a dose blocks an update");
        *reserved = Event::NONE;
    }
    require(ready(), "releasing the group settles the machine again");

    machine.selectProgramming(activeGroups[0]);
    require(!ready(), "programming blocks an update");
}

void firmwareUpdateKeepsBoilerFilled()
{
    StateMachineFixture machine;
    const auto &relays = machineConfig.relayConfig;
    machine.volumes.writeTeaWaterSetting(60000);
    machine.tick();
    machine.tick();
    require(machine.handler.readyForFirmwareUpdate(), "the update starts on a settled machine");

    machine.state.updatingFirmware = true;
    require(machine.state.backflushSettingBusy(), "settings changes over BLE are refused during the update");
    auto [one, two] = onGroups(Event::CONTINUOUS);
    machine.tick(one, two, true);
    std::tie(one, two) = onGroups(Event::CONTINUOUS_HELD);
    machine.tick(one, two, false, 2000, true);
    require(!machine.state.groupOneIsExtracting && !machine.state.groupTwoIsExtracting &&
                !machine.state.isExtractingTeaWater && machine.state.programmingTarget == ProgrammingTarget::NONE,
            "buttons start no drink, tea or programming during the update");
    require(!relayOn(pins::RELAY_GROUP_ONE, relays.groupOneInverted) &&
                !relayOn(pins::RELAY_GROUP_TWO, relays.groupTwoInverted) &&
                !relayOn(pins::RELAY_TEA, relays.teaInverted) &&
                !relayOn(pins::RELAY_BOILER_FILL, relays.boilerFillInverted) &&
                !relayOn(pins::RELAY_PUMP, relays.pumpInverted),
            "with a full boiler every output stays off during the update");

    testProbe = 1001;
    machine.tick(Event::NONE, Event::NONE, false, 2001);
    machine.tick();
    require(machine.state.isFillingBoiler && relayOn(pins::RELAY_BOILER_FILL, relays.boilerFillInverted) &&
                relayOn(pins::RELAY_PUMP, relays.pumpInverted) &&
                !relayOn(pins::RELAY_GROUP_ONE, relays.groupOneInverted) &&
                !relayOn(pins::RELAY_GROUP_TWO, relays.groupTwoInverted) &&
                !relayOn(pins::RELAY_TEA, relays.teaInverted),
            "a dry probe refills the boiler, and only the boiler, during the update");

    testProbe = 0;
    for (int sample = 0; sample < 2; ++sample)
    {
        machine.tick(Event::NONE, Event::NONE, false, 2001);
        machine.tick();
    }
    require(!machine.state.isFillingBoiler && !relayOn(pins::RELAY_BOILER_FILL, relays.boilerFillInverted) &&
                !relayOn(pins::RELAY_PUMP, relays.pumpInverted),
            "the safety fill stops after its overfill like a normal fill");

    machine.state.updatingFirmware = false;
    std::tie(one, two) = onGroups(Event::CONTINUOUS);
    machine.tick(one, two, true);
    require((machine.state.groupOneIsExtracting || machine.state.groupTwoIsExtracting) &&
                machine.state.isExtractingTeaWater,
            "the state handlers accept buttons again once the update ends");
}

namespace
{
struct TeaTest : StateMachineFixture
{
    TeaStateHandler tea{events.tea, state.isExtractingTeaWater,
                        volumes, state.programmingTarget};

    void step(bool pressed = false, uint32_t elapsed = 0, bool held = false)
    {
        testMillis += elapsed;
        events.tea = teaEvent(pressed, held);
        const auto previous = testStorage;
        tea.handleState();
        require(testStorage == previous, "tea learning must wait for physical outputs");
        actor.loop();
        save(state.groupValveOpen());
        require(testPins[pins::RELAY_TEA] ==
                    ((state.isExtractingTeaWater != machineConfig.relayConfig.teaInverted) ? HIGH : LOW),
                "tea valve must reflect extraction state with configured polarity");
    }
};
} // namespace

void teaNormalOperation()
{
    TeaTest machine;
    machine.step();
    machine.step(true);
    require(!machine.state.isExtractingTeaWater, "missing setting must prevent normal tea start");
    require(machine.volumes.writeTeaWaterSetting(3000), "normal tea setting must save");
    machine.step();
    require(!machine.state.isExtractingTeaWater, "configured tea must still require a press");
    machine.step(true);
    require(machine.state.isExtractingTeaWater, "press must start configured tea");
    machine.step(false, 2999);
    require(machine.state.isExtractingTeaWater, "tea must remain active one millisecond before limit");
    machine.step(false, 1);
    require(!machine.state.isExtractingTeaWater, "tea must stop exactly at configured limit");
    machine.step(true);
    machine.step(true, 100);
    require(!machine.state.isExtractingTeaWater && machine.volumes.getTeaWaterSetting() == 3000,
            "manual stop must not overwrite normal tea duration");
    machine.state.programmingTarget = ProgrammingTarget::GROUP_ONE;
    machine.step();
    require(machine.state.programmingTarget == ProgrammingTarget::GROUP_ONE &&
                !machine.state.isExtractingTeaWater,
            "group programming without a Tea press must not start tea");
}

void teaNormalRollover()
{
    TeaTest machine;
    require(machine.volumes.writeTeaWaterSetting(3000), "seed rollover tea duration");
    testMillis = 0xfffffa24u; // Wrap 1500ms after start, well before the deadline.
    machine.step(true);
    for (uint32_t elapsed : {1499u, 1500u, 1501u, 2999u, 3000u})
    {
        testMillis = uint32_t(0xfffffa24u + elapsed);
        machine.step();
        const bool expected = elapsed < 3000;
        if (machine.state.isExtractingTeaWater != expected)
            throw std::runtime_error("tea rollover elapsed=" + std::to_string(elapsed) +
                                     " expected active=" + std::to_string(expected) +
                                     " actual=" + std::to_string(machine.state.isExtractingTeaWater));
    }
}

void teaLearningRollover()
{
    for (uint32_t duration : {2999u, 3000u, 4100u})
    {
        TeaTest machine;
        require(machine.volumes.writeTeaWaterSetting(3000), "seed prior learning duration");
        machine.step(false, 2000, true);
        testMillis = 0xfffffa24u;
        machine.step(true);
        for (uint32_t elapsed : {1499u, 1500u, 1501u})
        {
            testMillis = uint32_t(0xfffffa24u + elapsed);
            machine.step();
            require(machine.state.isExtractingTeaWater &&
                        machine.state.programmingTarget == ProgrammingTarget::TEA,
                    "tea learning stays active before, exactly at and after wrap");
        }
        testMillis = uint32_t(0xfffffa24u + duration);
        machine.step();
        require(machine.state.isExtractingTeaWater, "learning ignores normal duration boundary");
        machine.step(true);
        require(!machine.state.isExtractingTeaWater &&
                    machine.state.programmingTarget == ProgrammingTarget::NONE,
                "rollover learning save stops water and releases ownership");
        PreferenceHelper rebootPreferences;
        VolumetricsHelper rebootVolumes{rebootPreferences};
        rebootVolumes.setup();
        // Independent duration, not subtraction using the firmware's host-width type.
        const auto actual = machine.volumes.getTeaWaterSetting();
        const auto reloaded = rebootVolumes.getTeaWaterSetting();
        if (actual != duration || reloaded != duration)
            throw std::runtime_error("tea learning rollover expected=" + std::to_string(duration) +
                                     " actual=" + std::to_string(actual) +
                                     " reload=" + std::to_string(reloaded));
    }
}

void teaProgramming()
{
    for (bool fail : {false, true})
    {
        TeaTest machine;
        if (fail) require(machine.volumes.writeTeaWaterSetting(20000), "seed old tea duration");
        auto &scale = machine.volumes.scale;
        scale.configure({1, 7, 1, 180, 0, 104, 1, 240, 0, 224, 1}, false, machine.preferences);
        scale.update({scale::Link::Ready, 1200, millis()});
        require(scale.begin(1, Event::LEFT_SINGLE_ESPRESSO), "reserve the scale while teaching tea");
        machine.step(false, 0, true);
        machine.step(true);
        machine.step(true, 2000);
        require(machine.volumes.getTeaWaterSetting() == 2000, "deferred duration applies immediately");
        machine.step(true);
        require(machine.state.isExtractingTeaWater, "a first learned duration works before flash commit");
        scale.release(1);
        testFailWrite = fail;
        machine.step(false, 1999);
        testFailWrite = false;
        require(machine.state.isExtractingTeaWater, "deferred write cannot cut a pour short");
        machine.step(false, 1);
        require(!machine.state.isExtractingTeaWater, "failed commit cannot extend the current pour");
        require(machine.volumes.getTeaWaterSetting() == (fail ? 20000u : 2000u), "next pour uses committed duration");
    }
    // Successful save, both persistence failure modes, and zero-duration rejection.
    for (int failure = 0; failure < 4; ++failure)
    {
        TeaTest machine;
        if (failure != 0)
            require(machine.volumes.writeTeaWaterSetting(3000), "prior setting must save");
        machine.step(false, 2000, true);
        require(!machine.state.isExtractingTeaWater && machine.state.programmingTarget == ProgrammingTarget::TEA,
                "Tea hold arms only Tea programming without dispensing");
        machine.step(true);
        require(machine.state.isExtractingTeaWater && machine.state.programmingTarget == ProgrammingTarget::TEA,
                "Tea press after its own hold starts learning even with missing setting");
        if (failure != 3)
        {
            machine.step(false, 4100);
            require(machine.state.isExtractingTeaWater,
                    "learning tea must ignore missing or expired normal duration");
        }
        testFailOpen = failure == 1;
        testFailWrite = failure == 2;
        machine.step(true);
        require(!machine.state.isExtractingTeaWater && machine.state.programmingTarget == ProgrammingTarget::NONE,
                "learning stop must exit programming regardless of save result");
        const unsigned long expected = failure == 0 ? 4100 : 3000;
        require(machine.volumes.getTeaWaterSetting() == expected,
                "successful learning must save elapsed time; failures must preserve old duration");
        testFailOpen = testFailWrite = false;
        PreferenceHelper rebootPreferences;
        VolumetricsHelper rebootVolumes{rebootPreferences};
        rebootVolumes.setup();
        require(rebootVolumes.getTeaWaterSetting() == expected,
                "persisted duration must match independent expected value after reboot");
    }
}
