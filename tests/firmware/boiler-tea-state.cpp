#include "StateMachineFixture.h"
#include "Scenarios.h"

namespace
{
struct BoilerTest : StateMachineFixture
{
    BoilerStateHandler boiler{state};

    BoilerTest() { boiler.setup(); }

    void step(uint32_t elapsed = 0)
    {
        testMillis += elapsed;
        boiler.handleState(millis());
        handler.applyOutputs(actor);
        require(testPins[pins::RELAY_BOILER_FILL] ==
                    ((state.outputs().fill != machineConfig.relayConfig.boilerFillInverted) ? HIGH : LOW),
                "fill valve must reflect filling state with configured polarity");
        require(testPins[pins::RELAY_PUMP] ==
                    ((state.outputs().fill != machineConfig.relayConfig.pumpInverted) ? HIGH : LOW),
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
    machine.history.load(machine.preferences);
    const auto before = testStorage;
    require(testPins[pins::OUT_BOILER_VOLTAGE] == LOW, "setup must disable probe voltage");
    testProbe = 1001;
    machine.step();
    require(testPins[pins::OUT_BOILER_VOLTAGE] == HIGH && !machine.state.outputs().fill,
            "initial dry probe must settle without starting filling");
    machine.step(10);
    machine.step(39);
    require(testPins[pins::OUT_BOILER_VOLTAGE] == HIGH && !machine.state.outputs().fill,
            "probe must still be settling at 49ms");
    testProbe = 1000;
    machine.step(1);
    require(!machine.state.outputs().fill, "1000 is full; sample must use settled reading");
    testProbe = 1001;
    machine.step(2000);
    require(testPins[pins::OUT_BOILER_VOLTAGE] == LOW && !machine.state.outputs().fill,
            "exactly 2000ms must not prepare a new sample");
    machine.step(1);
    require(testPins[pins::OUT_BOILER_VOLTAGE] == HIGH && !machine.state.outputs().fill,
            "2001ms must prepare but not sample the dry probe");
    machine.step(50);
    require(machine.state.outputs().fill, "1001 is dry and must start filling");
    machine.volumes.queueLearnedTea(2500);
    shots::Record shot{};
    shot.group = 1;
    shot.durationTenths = 60;
    machine.history.submit(shot, false, millis());
    machine.save();
    require(testStorage == before && shots::newest(machine.history.entries()) == 1,
            "fill allows history in RAM but neither history nor settings in flash");
    machine.sample(1001);
    require(machine.state.outputs().fill, "still-dry boiler must keep filling");
    machine.sample(1000);
    require(machine.state.outputs().fill && machine.boiler.updateReadiness() == UpdateReadiness::Blocked,
            "first full sample enters overfill and cannot authorize an update");
    machine.step(2000);
    require(machine.state.outputs().fill && testPins[pins::OUT_BOILER_VOLTAGE] == LOW,
            "overfill must still run at exactly 2000ms");
    machine.sample(1001, 1);
    require(!machine.state.outputs().fill,
            "overfill must stop even when its sample is dry");
    machine.save();
    require(testStorage.at("T_M") == 2500 && testStorage.count("SHOT01"), "drain pending writes after fill stops");
    machine.sample(1001);
    require(machine.state.outputs().fill, "dry sample after overfill must restart filling");

    testAdcFailure = AdcFailure::Read;
    machine.sample(0);
    require(!machine.state.outputs().fill && machine.boiler.updateReadiness() == UpdateReadiness::Blocked,
            "failed conversion stops filling without confirming a full boiler");
    machine.step(2000);
    require(testPins[pins::OUT_BOILER_VOLTAGE] == LOW, "failed sample must not cause immediate retries");
    testAdcFailure = AdcFailure::None;
    machine.sample(1001, 1);
    require(machine.state.outputs().fill, "a valid dry retry must restart filling");
    machine.sample(0);
    testAdcFailure = AdcFailure::Read;
    machine.sample(0);
    require(!machine.state.outputs().fill && machine.boiler.updateReadiness() == UpdateReadiness::Blocked,
            "failed overfill sample must not retain the earlier wet reading");
    testAdcFailure = AdcFailure::None;
    machine.sample(0);
    require(machine.boiler.updateReadiness() == UpdateReadiness::Ready, "successful zero is a real wet reading");
}

void boilerFillingHasNoDeadline()
{
    for (uint32_t start : {1u, 0xfffff000u, UINT32_MAX - 20u})
    {
        BoilerTest machine;
        testMillis = start;
        machine.sample(1001, 0);
        const uint32_t began = testMillis;
        for (uint32_t elapsed : {119999u, 120000u, 120001u, 240000u})
        {
            machine.step(began + elapsed - testMillis);
            require(machine.state.outputs().fill,
                    "dry boiler must keep filling beyond two minutes, including clock rollover");
            require(machine.boiler.fillingTooLong(millis()) == (elapsed >= 120000),
                    "warn at two minutes without stopping the fill");
        }
        machine.step(50); // Complete the pending dry probe conversion.
        machine.sample(1000);
        require(machine.state.outputs().fill, "full probe after prolonged filling still enters overfill");
        machine.sample(1000);
        require(!machine.state.outputs().fill, "full boiler stops after normal overfill without acknowledgement");
        require(!machine.boiler.fillingTooLong(millis()), "warning clears when the fill ends");
        machine.sample(1001);
        require(machine.state.outputs().fill, "later dry probe starts a new fill without acknowledgement");
        require(!machine.boiler.fillingTooLong(millis()), "a new fill starts a new warning timer");
    }
}

namespace
{
// The same event on every group this machine has.
std::pair<Event, Event> onGroups(Event event)
{
    return {event, GROUP_TWO_ACTIVE ? event : Event::NONE};
}

bool relayOn(uint8_t pin, bool inverted)
{
    return testPins[pin] == (inverted ? LOW : HIGH);
}
} // namespace

void firmwareUpdateNeedsSettledMachine()
{
    StateMachineFixture machine;
    auto ready = [&] { return machine.handler.updateReadiness() == UpdateReadiness::Ready; };
    auto blocked = [&] { return machine.handler.updateReadiness() == UpdateReadiness::Blocked; };
    require(blocked(), "a boiler not yet measured is not confirmed full");
    machine.tick(); // Powers the probe; the fixture's probe reads full.
    require(!ready(), "a powered but unread probe is not confirmed full");
    machine.tick();
    require(ready(), "an idle machine with a boiler read as full is settled");

    auto &scale = machine.volumes.scale;
    machine.volumes.dose.teach(scale::Program::Open, 0, false);
    machine.volumes.dose.teach(scale::Program::Armed, 180, false);
    require(scale.reservesProgramming() && !ready(), "an armed weight session blocks OTA");
    machine.volumes.dose.teach(scale::Program::Idle, 0, false);
    require(ready(), "canceling the program releases OTA admission");
    machine.volumes.dose.teach(scale::Program::Open, 0, false);
    require(!ready(), "an open program also blocks OTA");
    machine.state.updatingFirmware = true; // Force the interlock independently of admission.
    machine.tick();
    machine.state.updatingFirmware = false;
    require(ready() && !scale.reservesProgramming(), "an OTA abort cannot revive the program");

    testAdcFailure = AdcFailure::Read;
    machine.tick(Event::NONE, Event::NONE, false, 2001);
    require(!ready() && !blocked(), "a routine sample blocks flash admission without invalidating preparation");
    machine.tick();
    require(blocked() && !machine.state.outputs().fill && testPins[pins::OUT_BOILER_VOLTAGE] == LOW,
            "an ADC error invalidates prior full confirmation and blocks preparation as well as flash admission");
    testAdcFailure = AdcFailure::None;
    machine.tick(Event::NONE, Event::NONE, false, 2001);
    require(!ready(), "a retry must settle and convert before accepting OTA");
    machine.tick();
    require(ready(), "a valid wet retry permits OTA again");

    auto [one, two] = onGroups(Event::CONTINUOUS);
    machine.tick(one, two);
    require(!ready(), "a running drink blocks an update");
    machine.tick(one, two);
    require(ready(), "stopping the drink settles the machine again");

    machine.volumes.tea.setDuration(60000, false);
    machine.tick(Event::NONE, Event::NONE, true);
    require(!ready(), "running tea blocks an update");
    machine.tick(Event::NONE, Event::NONE, true);
    require(ready(), "stopping tea settles the machine again");

    testProbe = 1001;
    machine.tick(Event::NONE, Event::NONE, false, 2001);
    machine.tick();
    require(machine.state.outputs().fill && blocked(), "filling blocks preparation and flash admission");
    testProbe = 0;
    machine.tick(Event::NONE, Event::NONE, false, 2001);
    machine.tick();
    require(machine.state.outputs().fill && !ready(), "the overfill after a full reading still blocks an update");
    machine.tick(Event::NONE, Event::NONE, false, 2001);
    machine.tick();
    require(!machine.state.outputs().fill && ready(), "a refilled boiler settles the machine again");

    for (int group : activeGroups)
    {
        machine.tick(group == 1 ? Event::AUTO_BACKFLUSH : Event::NONE, group == 2 ? Event::AUTO_BACKFLUSH : Event::NONE);
        machine.tick(Event::NONE, Event::NONE, false, 10000);
        machine.tick();
        require(!ready(), "a group reserved for a dose blocks an update");
        machine.tick(group == 1 ? Event::CONTINUOUS : Event::NONE, group == 2 ? Event::CONTINUOUS : Event::NONE);
    }
    require(ready(), "releasing the group settles the machine again");

    machine.selectProgramming(activeGroups[0]);
    require(!ready(), "programming blocks an update");
}

void firmwareUpdateKeepsBoilerFilled()
{
    for (bool error : {false, true})
    {
        StateMachineFixture m;
        m.state.updatingFirmware = true;
        const auto read = [&](int value) {
            testProbe = value;
            m.tick(Event::NONE, Event::NONE, false, 2001);
            require(m.handler.updateReadiness() != UpdateReadiness::Ready, "a pending probe blocks the restart");
            m.tick();
        };
        read(2000);
        read(0);
        require(m.state.outputs().fill, "safety fill is in overfill");
        if (error) testAdcFailure = AdcFailure::Read;
        read(2000);
        testAdcFailure = AdcFailure::None;
        require(!m.state.outputs().fill && m.handler.updateReadiness() != UpdateReadiness::Ready,
                "a dry or failed overfill reading cannot authorize restart");
        read(0);
        require(m.handler.updateReadiness() == UpdateReadiness::Ready, "wet retry authorizes restart while OTA stays active");
    }
    StateMachineFixture machine;
    const auto &relays = machineConfig.relayConfig;
    machine.volumes.tea.setDuration(60000, false);
    machine.tick();
    machine.tick();
    require(machine.handler.updateReadiness() == UpdateReadiness::Ready, "the update starts on a settled machine");

    machine.state.updatingFirmware = true;
    require(machine.state.settingsBlockedByOperation(), "settings changes over BLE are refused during the update");
    auto [one, two] = onGroups(Event::CONTINUOUS);
    machine.tick(one, two, true);
    std::tie(one, two) = onGroups(Event::CONTINUOUS_HELD);
    machine.tick(one, two, false, 2000, true);
    require(!machine.state.groupOne.open() && !machine.state.groupTwo.open() &&
                !machine.state.outputs().tea && machine.state.programming.keypad() == ProgrammingTarget::NONE,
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
    require(machine.state.outputs().fill && relayOn(pins::RELAY_BOILER_FILL, relays.boilerFillInverted) &&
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
    require(!machine.state.outputs().fill && !relayOn(pins::RELAY_BOILER_FILL, relays.boilerFillInverted) &&
                !relayOn(pins::RELAY_PUMP, relays.pumpInverted),
            "the safety fill stops after its overfill like a normal fill");

    machine.state.updatingFirmware = false;
    std::tie(one, two) = onGroups(Event::CONTINUOUS);
    machine.tick(one, two, true);
    require((machine.state.groupOne.open() || machine.state.groupTwo.open()) &&
                machine.state.outputs().tea,
            "the state handlers accept buttons again once the update ends");
}

namespace
{
struct TeaTest : StateMachineFixture
{
    TeaStateHandler tea{events, state, volumes};

    void step(bool pressed = false, uint32_t elapsed = 0, bool held = false)
    {
        testMillis += elapsed;
        events.tea = teaEvent(pressed, held);
        const auto previous = testStorage;
        tea.handleState(millis());
        require(testStorage == previous, "tea learning must wait for physical outputs");
        handler.applyOutputs(actor);
        save();
        require(testPins[pins::RELAY_TEA] ==
                    ((state.outputs().tea != machineConfig.relayConfig.teaInverted) ? HIGH : LOW),
                "tea valve must reflect extraction state with configured polarity");
    }
};
} // namespace

void teaNormalOperation()
{
    {
        StateMachineFixture m;
        auto &scale = m.volumes.scale;
        m.volumes.dose.teach(scale::Program::Open, 0, false);
        m.volumes.dose.teach(scale::Program::Armed, 180, false);
        m.tick(Event::NONE, Event::NONE, true);
        m.tick(Event::NONE, Event::NONE, false, 2000, true);
        require(scale.reservesProgramming() && m.state.programming.keypad() == ProgrammingTarget::NONE,
                "a Tea hold cannot claim an armed weight program");
    }
    TeaTest machine;
    machine.step();
    machine.step(true);
    require(!machine.state.outputs().tea, "missing setting must prevent normal tea start");
    require(machine.volumes.tea.setDuration(3000, false) == CommandResult::Ok, "normal tea setting must save");
    machine.step();
    require(!machine.state.outputs().tea, "configured tea must still require a press");
    machine.step(true);
    require(machine.state.outputs().tea, "press must start configured tea");
    machine.step(false, 2999);
    require(machine.state.outputs().tea, "tea must remain active one millisecond before limit");
    machine.step(false, 1);
    require(!machine.state.outputs().tea, "tea must stop exactly at configured limit");
    machine.step(true);
    machine.step(true, 100);
    require(!machine.state.outputs().tea && machine.volumes.tea.duration() == 3000,
            "manual stop must not overwrite normal tea duration");
    machine.volumes.programming.claim(ProgrammingTarget::GROUP_ONE);
    require(machine.volumes.dose.teach(scale::Program::Open, 0, false) == CommandResult::Busy, "the scale cannot claim a keypad reservation");
    machine.step();
    require(machine.state.programming.keypad() == ProgrammingTarget::GROUP_ONE &&
                !machine.state.outputs().tea,
            "group programming without a Tea press must not start tea");
}

void teaNormalRollover()
{
    TeaTest machine;
    require(machine.volumes.tea.setDuration(3000, false) == CommandResult::Ok, "seed rollover tea duration");
    testMillis = 0xfffffa24u; // Wrap 1500ms after start, well before the deadline.
    machine.step(true);
    for (uint32_t elapsed : {1499u, 1500u, 1501u, 2999u, 3000u})
    {
        testMillis = uint32_t(0xfffffa24u + elapsed);
        machine.step();
        const bool expected = elapsed < 3000;
        if (machine.state.outputs().tea != expected)
            throw std::runtime_error("tea rollover elapsed=" + std::to_string(elapsed) +
                                     " expected active=" + std::to_string(expected) +
                                     " actual=" + std::to_string(machine.state.outputs().tea));
    }

    for (uint32_t lastStep : {1u, 17u})
    {
        require(machine.volumes.tea.setDuration(UINT32_MAX, false) == CommandResult::Ok, "seed the largest accepted Tea preset");
        machine.step(true);
        machine.step(false, UINT32_MAX - 1);
        require(machine.state.outputs().tea, "the maximum preset stays open until its deadline");
        machine.step(false, lastStep);
        require(!machine.state.outputs().tea, "the maximum preset closes at or after its deadline");
    }
}

void teaLearningRollover()
{
    for (uint32_t duration : {2999u, 3000u, 4100u})
    {
        TeaTest machine;
        require(machine.volumes.tea.setDuration(3000, false) == CommandResult::Ok, "seed prior learning duration");
        machine.step(false, 2000, true);
        testMillis = 0xfffffa24u;
        machine.step(true);
        for (uint32_t elapsed : {1499u, 1500u, 1501u})
        {
            testMillis = uint32_t(0xfffffa24u + elapsed);
            machine.step();
            require(machine.state.outputs().tea &&
                        machine.state.programming.keypad() == ProgrammingTarget::TEA,
                    "tea learning stays active before, exactly at and after wrap");
        }
        testMillis = uint32_t(0xfffffa24u + duration);
        machine.step();
        require(machine.state.outputs().tea, "learning ignores normal duration boundary");
        machine.step(true);
        require(!machine.state.outputs().tea &&
                    machine.state.programming.keypad() == ProgrammingTarget::NONE,
                "rollover learning save stops water and releases ownership");
        PreferenceHelper rebootPreferences;
        MachineSettings rebootVolumes{rebootPreferences};
        rebootVolumes.setup();
        // Independent duration, not subtraction using the firmware's host-width type.
        const auto actual = machine.volumes.tea.duration();
        const auto reloaded = rebootVolumes.tea.duration();
        if (actual != duration || reloaded != duration)
            throw std::runtime_error("tea learning rollover expected=" + std::to_string(duration) +
                                     " actual=" + std::to_string(actual) +
                                     " reload=" + std::to_string(reloaded));
    }

    for (const bool manualStop : {false, true})
    {
        TeaTest machine;
        require(machine.volumes.tea.setDuration(3000, false) == CommandResult::Ok, "seed the prior Tea preset");
        machine.step(false, 0, true);
        machine.step(true);
        machine.step(false, UINT32_MAX - 1);
        machine.step(manualStop, 17);
        require(!machine.state.outputs().tea && !machine.state.programming.busy() &&
                    machine.volumes.tea.duration() == 3000,
                "an unrepresentable learning duration stops Tea without overwriting its preset");
    }
}

void teaProgramming()
{
    for (bool fail : {false, true})
    {
        TeaTest machine;
        if (fail) require(machine.volumes.tea.setDuration(20000, false) == CommandResult::Ok, "seed old tea duration");
        auto &scale = machine.volumes.scale;
        require(machine.volumes.dose.setMode(DoseMode::BrewByWeight, false) == CommandResult::Ok, "confirm weight dosing");
        reportScale(scale, {scale::Link::Ready, 1200, millis()});
        require(scale.begin(1, Event::LEFT_SINGLE_ESPRESSO, millis(), ScaleControl::WeightDose{360, 0}), "reserve the scale while teaching tea");
        machine.step(false, 0, true);
        machine.step(true);
        machine.step(true, 2000);
        require(machine.volumes.tea.duration() == 2000, "deferred duration applies immediately");
        machine.step(true);
        require(machine.state.outputs().tea, "a first learned duration works before flash commit");
        scale.release(1);
        testFailWrite = fail;
        machine.step(false, 1999);
        require(machine.volumes.programming.busy(), "tea must keep its pending write until the valve closes");
        require(machine.state.outputs().tea, "deferred write cannot cut a pour short");
        machine.step(false, 1);
        testFailWrite = false;
        require(!machine.state.outputs().tea, "failed commit cannot extend the current pour");
        require(machine.volumes.tea.duration() == (fail ? 20000u : 2000u), "next pour uses committed duration");
    }
    // Successful save, both persistence failure modes, and zero-duration rejection.
    for (int failure = 0; failure < 4; ++failure)
    {
        TeaTest machine;
        if (failure != 0)
            require(machine.volumes.tea.setDuration(3000, false) == CommandResult::Ok, "prior setting must save");
        machine.step(false, 2000, true);
        require(!machine.state.outputs().tea && machine.state.programming.keypad() == ProgrammingTarget::TEA,
                "Tea hold arms only Tea programming without dispensing");
        machine.step(true);
        require(machine.state.outputs().tea && machine.state.programming.keypad() == ProgrammingTarget::TEA,
                "Tea press after its own hold starts learning even with missing setting");
        if (failure != 3)
        {
            machine.step(false, 4100);
            require(machine.state.outputs().tea,
                    "learning tea must ignore missing or expired normal duration");
        }
        testFailOpen = failure == 1;
        testFailWrite = failure == 2;
        machine.step(true);
        require(!machine.state.outputs().tea && machine.state.programming.keypad() == ProgrammingTarget::NONE,
                "learning stop must exit programming regardless of save result");
        const unsigned long expected = failure == 0 ? 4100 : 3000;
        require(machine.volumes.tea.duration() == expected,
                "successful learning must save elapsed time; failures must preserve old duration");
        testFailOpen = testFailWrite = false;
        PreferenceHelper rebootPreferences;
        MachineSettings rebootVolumes{rebootPreferences};
        rebootVolumes.setup();
        require(rebootVolumes.tea.duration() == expected,
                "persisted duration must match independent expected value after reboot");
    }
}
