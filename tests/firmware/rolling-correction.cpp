#include "state/RollingCorrection.h"
#include "StateMachineFixture.h"
#include "storage/Diagnostics.h"
#include <initializer_list>
#include <unity.h>

void rollingCorrection()
{
    RollingCorrection stable;
    TEST_ASSERT_EQUAL_INT(0, stable.offsetTenths(360));
    for (uint16_t cutoff : {uint16_t{360}, uint16_t{347}})
    {
        stable.record(cutoff + 13, cutoff);
        TEST_ASSERT_EQUAL_INT_MESSAGE(13, stable.offsetTenths(360), "learn overshoot from the actual cutoff");
    }

    RollingCorrection noisy;
    for (int settled : {360, 362, 358, 361, 359})
        noisy.record(settled, 350);
    TEST_ASSERT_EQUAL_INT(10, noisy.offsetTenths(360));

    for (int outlier : {348, 400})
    {
        RollingCorrection window;
        for (int settled : {362, 362, 362, 362, outlier})
            window.record(settled, 350);
        TEST_ASSERT_EQUAL_INT_MESSAGE(12, window.offsetTenths(360), "a lone newest outlier cannot move a stable estimate");
    }

    RollingCorrection warmingUp;
    warmingUp.record(348, 350);
    warmingUp.record(360, 350);
    TEST_ASSERT_EQUAL_INT_MESSAGE(7, warmingUp.offsetTenths(360), "an undershoot counts as a zero sample, not an empty slot");
    warmingUp.record(399, 350);
    TEST_ASSERT_EQUAL_INT_MESSAGE(10, warmingUp.offsetTenths(360), "limit outliers as soon as three samples exist");

    RollingCorrection rising;
    RollingCorrection falling;
    for (int settled : {358, 358, 358, 370, 370})
        rising.record(settled, 350);
    for (int settled : {370, 370, 358, 358, 358})
        falling.record(settled, 350);
    TEST_ASSERT_EQUAL_INT(15, rising.offsetTenths(360));
    TEST_ASSERT_EQUAL_INT(10, falling.offsetTenths(360));
    rising.record(370, 350);
    TEST_ASSERT_EQUAL_INT_MESSAGE(18, rising.offsetTenths(360), "the sixth sample evicts the oldest");

    RollingCorrection capped;
    capped.record(INT32_MAX, 350);
    TEST_ASSERT_EQUAL_INT(50, capped.offsetTenths(204));
    TEST_ASSERT_EQUAL_INT(50, capped.offsetTenths(200));
    TEST_ASSERT_EQUAL_INT(49, capped.offsetTenths(199));
    TEST_ASSERT_EQUAL_INT(0, capped.offsetTenths(0));
    capped = {};
    TEST_ASSERT_EQUAL_INT(0, capped.offsetTenths(360));
}

namespace
{
constexpr Event first = Event::LEFT_SINGLE_ESPRESSO;
constexpr Event second = Event::LEFT_DOUBLE_ESPRESSO;
constexpr scale::Request weightSettings{1, 42, 1, 240, 0, 240, 0, 240, 0, 240, 0};
constexpr uint32_t interval = 60000;

// Follow a real scale session to closure. The one-tenth gap distinguishes
// the expected correction from a cutoff one unit too early or too late.
uint32_t reachCutoff(ScaleControl &scale, int group, Event button, int cutoff)
{
    using Progress = ScaleControl::Progress;
    scale.update({scale::Link::Ready, 50, millis()});
    require(scale.begin(group, button, millis()), "ready scale accepts the dose");
    const auto tare = scale.tareRequest();
    scale.update({scale::Link::Ready, 0, millis(), tare});
    require(scale.progress(button, 0, millis()) == Progress::Taring, "require a second fresh tare reading");
    testMillis += 100;
    scale.update({scale::Link::Ready, 0, millis(), tare});
    require(scale.progress(button, 0, millis()) == Progress::Running, "fresh zero allows the pour");
    scale.update({scale::Link::Ready, cutoff - 1, millis(), tare});
    require(scale.progress(button, 10, millis()) == Progress::Running, "stay open below the expected cutoff");
    scale.update({scale::Link::Ready, cutoff, millis(), tare});
    require(scale.progress(button, 10, millis()) == Progress::Reached, "close at the expected cutoff");
    scale.release(group);
    return tare;
}

void reportPlateau(ScaleControl &scale, uint32_t tare, int settled)
{
    for (uint32_t wait : {600u, 900u})
    {
        testMillis += wait;
        scale.update({scale::Link::Ready, settled, millis(), tare});
    }
}

void learn(ScaleControl &scale, int group, Event button, int cutoff, int settled)
{
    reportPlateau(scale, reachCutoff(scale, group, button, cutoff), settled);
    require(scale.settled() && scale.lastShotWeight() == settled, "a fresh plateau records the final weight");
}
}

void correctionPersistence()
{
    StateMachineFixture m;
    auto &scale = m.volumes.scale;
    testMillis = UINT32_MAX - 2500;
    const auto configuredAt = millis();
    m.enableWeight(weightSettings);
    const auto before = testBlobWrites;
    learn(scale, 1, first, 240, 250);
    learn(scale, 1, second, 240, 262);
    learn(scale, 2, first, 240, 257);
    const auto oldSnapshot = testBlobs.at("DOSE_CFG");
    m.save();
    require(testBlobWrites == before, "batch multiple eligible shots across clock rollover");

    testMillis = configuredAt + interval - 1;
    m.save();
    require(testBlobWrites == before, "no correction write one millisecond before the interval");
    m.tick(Event::CONTINUOUS, Event::NONE, false, 1);
    require(m.state.groupOne.open() && testBlobWrites == before, "defer the due write while the valve is open");
    testFailWriteKey = "DOSE_CFG";
    m.tick(Event::CONTINUOUS, Event::NONE, false, 0);
    const auto attemptedAt = millis();
    require(testBlobWrites == before + 1 && scale.dosingAllowed() && testBlobs.at("DOSE_CFG") == oldSnapshot,
            "a failed idle save keeps the old snapshot and the live offsets usable");
    testFailWriteKey.clear();
    testMillis = attemptedAt + interval - 1;
    m.save();
    require(testBlobWrites == before + 1, "failed writes observe the same bound");
    ++testMillis;
    m.save();
    m.save();
    require(testBlobWrites == before + 2, "retry once and do not rewrite a clean snapshot");

    VolumetricsHelper reboot(m.preferences);
    reboot.setup();
    reachCutoff(reboot.scale, 2, second, 240);
    reachCutoff(reboot.scale, 1, second, 218);
    reachCutoff(reboot.scale, 2, first, 223);
    // Learning again after reboot needs the previous sample, not just its offset.
    learn(reboot.scale, 1, first, 230, 252);
    reachCutoff(reboot.scale, 1, first, 222); // (10 + 2 × 22) / 3 = 18.
    reboot.scale.persistCorrection(m.preferences);

    const auto stored = testBlobs.at("DOSE_CFG");
    for (char invalid : {char{0}, char{52}})
    {
        // Group one's first window holds two samples at offsets 155 and 156.
        testBlobs.at("DOSE_CFG")[156] = invalid;
        const auto corrupt = testBlobs.at("DOSE_CFG");
        reboot.setup();
        require(!reboot.scale.dosingAllowed() && testBlobs.at("DOSE_CFG") == corrupt,
                "do not silently replace an invalid correction encoding");
        testBlobs.at("DOSE_CFG") = stored;
    }
    testBlobs.at("DOSE_CFG")[0] = 1;
    reboot.setup();
    require(!reboot.scale.dosingAllowed(), "a v1 tag cannot reinterpret a longer record as valid settings");
}

void correctionWriteFaults()
{
    using diagnostics::Code;
    using diagnostics::journal;
    const auto errors = [] { return journal.entries().totals[unsigned(Code::SettingsWrite)].count; };
    for (bool markerFault : {false, true})
    {
        StateMachineFixture m;
        auto &scale = m.volumes.scale;
        m.enableWeight(weightSettings);
        journal.clear();
        learn(scale, 1, first, 240, 250);
        const auto before = testBlobWrites;
        if (markerFault)
            testFailReadKey = "DOSE_CFG_SEEN";
        else
            testFailWriteKey = "DOSE_CFG";
        for (int minute = 0; minute < 60; ++minute)
        {
            testMillis += interval;
            scale.persistCorrection(m.preferences);
        }
        require(errors() == 1 && scale.dosingAllowed(), "an hour of a sustained learning fault logs once and leaves presets usable");
        require(testBlobWrites - before == (markerFault ? 1u : 60u),
                "retry failed blobs once per minute and never rewrite a confirmed blob for an unreadable marker");
        if (markerFault)
        {
            VolumetricsHelper reboot(m.preferences);
            reboot.setup();
            reachCutoff(reboot.scale, 1, first, 230);
            require(scale.setTarget(1, 310, false, m.preferences) == 2 && !scale.dosingAllowed() &&
                        scale.doseSettings().targets[1] == 240,
                    "an explicit edit still needs the marker before applying or acknowledging its settings");
            testFailReadKey.clear();
            reboot.setup();
            reachCutoff(reboot.scale, 1, first, 230);
            reachCutoff(reboot.scale, 1, second, 310);
        }
        else
        {
            testFailWriteKey.clear();
            testFailOpen = true;
            testMillis += interval;
            scale.persistCorrection(m.preferences);
            testFailOpen = false;
            require(errors() == 1 && testBlobWrites == before + 60, "a failed handle open is part of the same outage");
            testMillis += interval;
            scale.persistCorrection(m.preferences);
            require(!journal.activeContexts(Code::SettingsWrite), "a successful retry clears the active fault");
            learn(scale, 1, first, 230, 252);
            testFailWriteKey = "DOSE_CFG";
            testMillis += interval;
            scale.persistCorrection(m.preferences);
            testFailWriteKey.clear();
            require(errors() == 2, "a new outage after a successful retry logs another event");
        }
    }
}

void correctionPowerCuts()
{
    for (const auto cut : {PowerCut::BeforeCommit, PowerCut::AfterCommit})
    {
        StateMachineFixture m;
        auto &scale = m.volumes.scale;
        m.enableWeight(weightSettings);
        learn(scale, 1, first, 240, 250);
        learn(scale, 2, first, 240, 257);
        testMillis += interval;
        m.save();
        learn(scale, 1, first, 230, 252);
        testMillis += interval;
        testPowerCut = cut;
        testPowerCutKey = "DOSE_CFG";
        auto observed = PowerCut::None;
        try { m.save(); }
        catch (PowerCut boundary) { observed = boundary; }
        testPowerCutKey.clear();
        testPowerCut = PowerCut::None;
        require(observed == cut, "interrupt the learning-only replacement at the selected boundary");

        VolumetricsHelper reboot(m.preferences);
        reboot.setup();
        require(reboot.scale.dosingAllowed() && reboot.scale.doseSettings().targets == DoseValues{240, 240, 240, 240},
                "both sides of the cut leave the original targets usable");
        reachCutoff(reboot.scale, 1, first, cut == PowerCut::AfterCommit ? 222 : 230);
        reachCutoff(reboot.scale, 2, first, 223);
    }
}

void correctionSettlementDuringEdits()
{
    for (bool modeChange : {false, true})
    {
        StateMachineFixture m;
        auto &scale = m.volumes.scale;
        m.enableWeight(weightSettings);
        const auto tare = reachCutoff(scale, 1, first, 240);
        if (modeChange)
        {
            require(scale.setMode(scale::Mode::Off, true, false, m.preferences) == 0, "change mode while a shot is settling");
            m.enableWeight(weightSettings);
        }
        else
            require(scale.setTarget(1, 310, false, m.preferences) == 0, "edit a different button while a shot is settling");
        reportPlateau(scale, tare, 252);
        reachCutoff(scale, 1, first, modeChange ? 240 : 228);
        reachCutoff(scale, 1, second, modeChange ? 240 : 310);
    }

    StateMachineFixture m;
    auto &scale = m.volumes.scale;
    m.enableWeight(weightSettings);
    learn(scale, 1, first, 240, 250);
    const auto tare = reachCutoff(scale, 1, first, 230);
    require(scale.setTarget(0, 260, false, m.preferences) == 0, "edit the settling button's own target");
    reportPlateau(scale, tare, 252);
    learn(scale, 1, first, 260, 275);
    testFailWriteKey = testFailReadKey = "DOSE_CFG";
    require(scale.setTarget(1, 310, false, m.preferences) == 2 && !scale.dosingAllowed(),
            "a failed edit with no readback cannot safely keep dosing");
    testFailWriteKey.clear();
    testFailReadKey.clear();
    m.tick(Event::NONE, Event::NONE, false, 5000);
    require(scale.dosingAllowed(), "recover the durable snapshot without rebooting");
    reachCutoff(scale, 1, first, 260);
    reachCutoff(scale, 1, second, 240);
}

void correctionInvalidation()
{
    using scale::Mode;
    for (bool modeChange : {false, true})
        for (bool published : {false, true})
        {
            StateMachineFixture m;
            auto &scale = m.volumes.scale;
            m.enableWeight(weightSettings);
            learn(scale, 1, first, 240, 253);
            learn(scale, 2, first, 240, 260);
            learn(scale, 2, second, 240, 248);
            require(scale.setDoseName(0, "House", false, m.preferences) == 0, "rename saves learning without invalidating it");
            const auto tare = reachCutoff(scale, 1, first, 227);
            testMillis += 600;
            auto reading = scale::Sample{scale::Link::Ready, 250, millis(), tare};
            if (modeChange)
                reading.interrupted = true;
            else
                reading.receivedGeneration = ++scale::Sample::generation;
            scale.update(reading);
            require(scale.settled() && scale.lastShotWeight() == 227, "settlement cannot carry across a connection interruption");
            learn(scale, 1, first, 227, 252); // Buffered offset of 21 differs from the saved 13.
            if (published)
            {
                testMillis += interval;
                testFailAckKey = "DOSE_CFG";
            }
            else
                testFailWriteKey = "DOSE_CFG";
            const auto result = modeChange ? scale.setMode(Mode::Off, true, false, m.preferences)
                                           : scale.setTarget(0, 260, false, m.preferences);
            testFailAckKey.clear();
            testFailWriteKey.clear();
            require(result == 2 && scale.dosingAllowed() != published, "keep confirmed old data or wait for durable reconciliation");
            const auto writes = testBlobWrites;
            m.save();
            require(testBlobWrites == writes, "even a due correction save waits for an ambiguous settings write to resolve");
            m.tick(Event::NONE, Event::NONE, false, 5000);
            require(scale.dosingAllowed(), "idle reload resolves a failed acknowledgment");
            VolumetricsHelper reboot(m.preferences);
            reboot.setup();
            for (auto *control : {&scale, &reboot.scale})
            {
                require(control->doseSettings().names[0][0] == 'H', "retain names across correction invalidation");
                if (modeChange && published)
                {
                    require(control->doseSettings().mode == Mode::Off && control->doseSettings().targets == DoseValues{},
                            "a published mode change clears every target with its corrections");
                    require(control->setMode(Mode::Brew, true, false, m.preferences) == 0 &&
                                control->setTarget(1, 240, false, m.preferences) == 0,
                            "re-enter weight mode and reprogram an old target");
                    reachCutoff(*control, 2, second, 240);
                    continue;
                }
                const int oldCutoff = control == &scale ? 219 : 227;
                reachCutoff(*control, 1, first, published ? 260 : oldCutoff);
                reachCutoff(*control, 2, first, published ? 260 : 220);
                reachCutoff(*control, 2, second, 232);
            }
        }
}
