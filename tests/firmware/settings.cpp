#include "StateMachineFixture.h"
#include "Scenarios.h"
#include "drivers/Relay.h"
#include "drivers/Solenoid.h"
#include "storage/Diagnostics.h"

void backflushSetting()
{
    using backflush::Result;
    StateMachineFixture machine;
    backflush::Mailbox mailbox;
    auto check = [&](uint8_t id, uint8_t count, Result result) {
        const auto reply = mailbox.read();
        require(reply.version == 1 && reply.id == id && reply.count == count && reply.result == result &&
                    machine.volumes.backflushCycles() == count, "READ must report the committed setting and request outcome");
    };
    auto process = [&] { machine.volumes.processBackflushSetting(mailbox, machine.state.backflushSettingBusy()); };
    auto send = [&](std::initializer_list<uint8_t> bytes) {
        mailbox.enqueue(bytes.begin(), bytes.size());
        process();
    };
    check(0, 5, Result::Saved);
    for (uint32_t corrupt : {0u, 11u, 257u})
    {
        testStorage["BF_CYCLES"] = corrupt;
        machine.volumes.setup();
        check(0, 5, Result::Saved);
    }
    testStorage.clear();
    send({});
    check(0, 5, Result::Invalid);
    send({1, 0, 7});
    check(0, 5, Result::Invalid);
    send({2, 1, 7});
    check(1, 5, Result::Invalid);
    send({1, 2});
    check(2, 5, Result::Invalid);
    send({1, 3, 7, 0});
    check(3, 5, Result::Invalid);
    send({1, 4, 0});
    check(4, 5, Result::Invalid);
    send({1, 5, 11});
    check(5, 5, Result::Invalid);
    const uint8_t request[] = {1, 6, 1};
    mailbox.enqueue(request, sizeof(request));
    check(5, 5, Result::Invalid);
    mailbox.disconnect();
    process();
    check(5, 5, Result::Invalid);
    uint8_t id = 6;
    testProbe = 1001;
    machine.tick();
    machine.tick();
    send({1, id, 1});
    testProbe = 0;
    for (int sample = 0; sample < 2; ++sample)
    {
        machine.tick(Event::NONE, Event::NONE, false, 2001);
        machine.tick();
    }
    send({1, id, 1}); // Replaying a busy request after stop must not save it.
    check(id++, 5, Result::Busy);
    machine.volumes.writeTeaWaterSetting(3000);
    machine.tick(Event::NONE, Event::NONE, true);
    send({1, id, 1});
    machine.tick(Event::NONE, Event::NONE, true);
    check(id++, 5, Result::Busy);
    testStorage.erase("T_M");
    for (int group : activeGroups)
    {
        machine.tick(group == 1 ? Event::AUTO_BACKFLUSH : Event::NONE, group == 2 ? Event::AUTO_BACKFLUSH : Event::NONE);
        send({1, id, 1});
        check(id++, 5, Result::Busy);
        machine.tick(Event::NONE, Event::NONE, false, 10000);
        send({1, id, 1});
        check(id++, 5, Result::Busy);
        machine.tick(group == 1 ? Event::CONTINUOUS : Event::NONE, group == 2 ? Event::CONTINUOUS : Event::NONE);
    }
    require(testStorage.empty(), "invalid, disconnected and busy writes must not touch storage");
    send({1, 255, 1});
    check(255, 1, Result::Saved);
    testFailWrite = true;
    send({1, 1, 1}); // New ID but unchanged value: no flash write.
    check(1, 1, Result::Saved);
    send({1, 2, 10});
    check(2, 1, Result::StorageError);
    testFailWrite = false;
    testFailOpen = true;
    send({1, 3, 10});
    check(3, 1, Result::StorageError);
    testFailOpen = false;
    PreferenceHelper retainedStore;
    VolumetricsHelper retained{retainedStore};
    retained.setup();
    require(retained.backflushCycles() == 1, "failed save retains persisted count");

    for (uint8_t count : {1, 10})
    {
        send({1, id, count});
        check(id++, count, Result::Saved);
        PreferenceHelper preferences;
        VolumetricsHelper reboot{preferences};
        reboot.setup();
        require(reboot.backflushCycles() == count, "cycle count survives reboot");
        require(!machine.state.backflushSettingBusy(), "settings never start a backflush");
        for (int group : activeGroups)
        {
            machine.tick(group == 1 ? Event::AUTO_BACKFLUSH : Event::NONE,
                         group == 2 ? Event::AUTO_BACKFLUSH : Event::NONE);
            for (int cycle = 1; cycle <= count; ++cycle)
            {
                machine.tick(Event::NONE, Event::NONE, false, 9999);
                require(machine.state.outputs().pump(), "each configured cycle runs for ten seconds");
                machine.tick(Event::NONE, Event::NONE, false, 1);
                require(!machine.state.outputs().pump(), "pump stops at ten seconds");
                if (cycle < count)
                {
                    send({1, id, 1});
                    check(id++, count, Result::Busy);
                    machine.tick(Event::NONE, Event::NONE, false, 5000);
                    require(machine.state.outputs().pump(), "pause ends after five seconds");
                }
            }
            require(!machine.state.backflushSettingBusy(), "no pause after the configured last cycle");
        }
    }
}

void settingsKeyMapping()
{
    testStorage.clear();
    testBlobs.clear();
    testFailOpen = testFailWrite = false;
    const Event doses[] = {Event::LEFT_SINGLE_ESPRESSO, Event::LEFT_DOUBLE_ESPRESSO,
                           Event::RIGHT_SINGLE_ESPRESSO, Event::RIGHT_DOUBLE_ESPRESSO};
    const char *keys[] = {"FM_P_L_S", "FM_P_L_D", "FM_P_R_S", "FM_P_R_D"};
    const uint32_t values[] = {101, 202, 303, 404};
    for (unsigned i = 0; i < 4; ++i)
        testStorage[keys[i]] = values[i];
    testStorage["T_M"] = 5050;

    PreferenceHelper preferences;
    VolumetricsHelper volumes{preferences};
    testFailReadKey = keys[2];
    volumes.setup();
    testFailReadKey.clear();
    require(!testStorage.count("DOSES") && !volumes.getFlowMeterSetting(doses[0]), "never migrate a partial read");
    testFailWrite = true;
    volumes.setup();
    testFailWrite = false;
    require(!testStorage.count("DOSES"), "failed migration leaves only legacy keys");
    for (unsigned i = 0; i < 4; ++i)
        require(volumes.getFlowMeterSetting(doses[i]) == values[i], "each stored dose key must load independently");
    require(volumes.getTeaWaterSetting() == 5050, "stored tea key must load independently");

    volumes.setup();
    require(testBlobs.at("DOSES").size() == 17 && testBlobs.at("DOSES")[0] == 1, "retry migration to version one");
    const auto migrated = testStorage;
    for (unsigned i = 0; i < 4; ++i)
    {
        require(volumes.writeFlowMeterSetting(doses[i], values[i] + 10), "each dose must be writable");
        require(testStorage == migrated, "dose writes leave the migration source alone");
        for (unsigned j = 0; j < 4; ++j)
            require(testStoredDose(j) == values[j] + (j <= i ? 10 : 0), "only the requested target changes");
    }
    VolumetricsHelper reboot{preferences};
    reboot.setup();
    for (unsigned i = 0; i < 4; ++i)
        require(reboot.getFlowMeterSetting(doses[i]) == values[i] + 10, "the record outranks stale legacy keys");

    testFailReadKey = "DOSES";
    reboot.setup();
    testFailReadKey.clear();
    require(reboot.setDose(0, 888, false) == 2, "never overwrite unreadable siblings");
    reboot.configureDoses({1, 2, 10, 0}, false);
    require(reboot.doseStatus()[2] == 3, "blank fields cannot replace unreadable siblings");
    testBlobs.at("DOSES")[0] = 2;
    VolumetricsHelper unknown{preferences};
    unknown.setup();
    require(!unknown.getFlowMeterSetting(doses[0]), "an unknown version must not revive legacy settings");
    testBlobs.at("DOSES").resize(8);
    reboot.setup();
    require(reboot.getFlowMeterSetting(doses[0]) == 111, "a truncated record preserves active doses");
    reboot.configureDoses({1, 1, 111, 0, 212, 0, 57, 1, 158, 1}, false);
    require(testStoredDose(3) == 414 && testBlobs.at("DOSES")[0] == 1, "a complete request repairs the record");
    auto expectedTea = testStorage;
    require(volumes.writeTeaWaterSetting(6060), "tea duration must be writable");
    expectedTea["T_M"] = 6060;
    require(testStorage == expectedTea, "tea write must modify only its own NVS key");

    const network::Packet broker{{1, 0x5b, 7, 'A', 0, 0, 'h', 'a', 0, 0, 0}, 11};
    testNetworkBytes.assign(reinterpret_cast<const char *>(broker.bytes), broker.length);
    const auto restored = PreferenceHelper::readNetwork();
    require(restored.length == broker.length && !memcmp(restored.bytes, broker.bytes, broker.length),
            "OTA must preserve the existing network/config record including embedded zeros");
    const network::Packet off{{0}, 1};
    testFailOpen = true;
    require(!PreferenceHelper::readNetwork().length && !PreferenceHelper::writeNetwork(off), "network open failure");
    testFailOpen = false;
    testFailWrite = true;
    require(!PreferenceHelper::writeNetwork(off) && testNetworkBytes.size() == broker.length, "failed write retains broker");
    testFailWrite = false;
    network::Packet oversized;
    oversized.length = sizeof(oversized.bytes) + 1;
    require(!PreferenceHelper::writeNetwork({}) && !PreferenceHelper::writeNetwork(oversized) &&
                testNetworkBytes.size() == broker.length, "reject invalid packet sizes before touching storage");
    require(PreferenceHelper::writeNetwork(off) && testNetworkBytes == std::string(1, '\0') && testStorage == expectedTea,
            "disabling the network must replace only the network record");
}

void settingsInvalidAndLoadFailure()
{
    testStorage.clear();
    testFailOpen = testFailWrite = false;
    PreferenceHelper preferences;
    using Read = PreferenceHelper::Read;
    scale::Request scaleBytes{};
    require(preferences.readScale(scaleBytes) == Read::Unreadable, "a closed handle cannot establish absence");
    require(preferences.open() && preferences.readScale(scaleBytes) == Read::Missing, "a missing scale key is confirmed by NVS");
    testFailReadKey = "SCALE";
    require(preferences.readScale(scaleBytes) == Read::Unreadable, "an NVS lookup error does not establish absence");
    testFailReadKey.clear();
    testStorage["SCALE"] = 0;
    testScaleBytes.clear();
    require(preferences.readScale(scaleBytes) == Read::Unreadable, "even a malformed key is present");
    testStorage.erase("SCALE");
    preferences.close();
    {
        PreferenceHelper other;
        uint32_t untouched = 42;
        require(other.open() && preferences.readULong(PreferenceKey::TeaWaterMilliseconds, untouched) == Read::Unreadable &&
                    untouched == 42 && preferences.readScale(scaleBytes) == Read::Unreadable,
                "opening another handle cannot revive a closed one");
    }
    VolumetricsHelper volumes{preferences};
    volumes.setup();
    ShotHistory history;
    history.load(preferences);
    require(volumes.getFlowMeterSetting(Event::LEFT_SINGLE_ESPRESSO) == 0 &&
                volumes.getTeaWaterSetting() == 0, "missing keys must load default zero values");
    uint32_t scalar = 77;
    require(preferences.readULong(PreferenceKey::INVALID, scalar) == Read::Unreadable && scalar == 77,
            "invalid key must leave the destination untouched");
    require(!preferences.setULong(PreferenceKey::INVALID, 123), "invalid preference key must not save");
    for (Event event : {Event::CONTINUOUS, Event::CONTINUOUS_HELD, Event::AUTO_BACKFLUSH, Event::NONE})
    {
        require(volumes.getFlowMeterSetting(event) == 0, "non-dose events must have no dose setting");
        require(!volumes.writeFlowMeterSetting(event, 123), "non-dose events must not save a dose");
    }
    require(testStorage == decltype(testStorage){{"BOOTS", 1}}, "invalid settings must not create NVS keys; boot counts power-ons");

    require(volumes.writeFlowMeterSetting(Event::LEFT_SINGLE_ESPRESSO, 71), "seed active dose");
    require(volumes.writeTeaWaterSetting(8000), "seed active tea");
    require(preferences.writeDoses({99, 0, 0, 0}), "change stored dose independently");
    testStorage["T_M"] = 9000;
    testFailOpen = true;
    volumes.setup();
    require(volumes.getFlowMeterSetting(Event::LEFT_SINGLE_ESPRESSO) == 71 &&
                volumes.getTeaWaterSetting() == 8000, "failed NVS load must preserve active settings");
    ShotHistory unreadable;
    unreadable.load(preferences);
    require(unreadable.entries().boot == 0 && testStorage.at("BOOTS") == 1,
            "a shot history that cannot be read counts no boot");
    PreferenceHelper freshPreferences;
    VolumetricsHelper fresh{freshPreferences};
    fresh.setup();
    require(fresh.getFlowMeterSetting(Event::LEFT_SINGLE_ESPRESSO) == 0 &&
                fresh.getTeaWaterSetting() == 0, "failed initial load must leave default settings");
    testFailOpen = false;
    volumes.setup();
    require(volumes.getFlowMeterSetting(Event::LEFT_SINGLE_ESPRESSO) == 99 &&
                volumes.getTeaWaterSetting() == 9000, "load must recover after NVS becomes available");
}

void persistencePowerCuts()
{
    using Read = PreferenceHelper::Read;
    for (const auto cut : {PowerCut::BeforeCommit, PowerCut::AfterCommit})
    {
        testStorage = {{"FM_P_L_S", 0x10023}, {"FM_P_R_D", 17}, {"T_M", 2300}};
        testBlobs.clear();
        const bool committed = cut == PowerCut::AfterCommit;
        auto interrupt = [&](auto write) {
            testPowerCut = cut;
            try
            {
                PreferenceHelper interrupted;
                write(interrupted);
            }
            catch (PowerCut observed)
            {
                require(observed == cut, "interrupt at the selected boundary");
                return;
            }
            testPowerCut = PowerCut::None;
            require(false, "the save never reached its NVS write");
        };
        interrupt([](PreferenceHelper &store) { VolumetricsHelper{store}.setup(); });
        require(bool(testBlobs.count("DOSES")) == committed && !testStorage.count("DOSES_SEEN"),
                "the marker is never written before the first record is acknowledged");
        PreferenceHelper store;
        VolumetricsHelper migrated{store};
        migrated.setup();
        require(testStoredDose(0) == 0x10023 && testStoredDose(1) == 0 && testStoredDose(2) == 0 &&
                    testStoredDose(3) == 17 && testStorage.at("FM_P_L_S") == 0x10023 &&
                    testStorage.at("FM_P_R_D") == 17 && migrated.getTeaWaterSetting() == 2300 && testStorage.count("DOSES_SEEN"),
                "a reboot retries an interrupted migration and retains unprogrammed buttons and rollback keys");

        const DoseValues next{0x20345, 0x5678, 901, 72};
        const scale::Request oldScale{1, 0, 0, 110, 0, 210, 0, 130, 0, 240, 0};
        const scale::Request newScale{1, 0, 1, 199, 0, 180, 0, 64, 1, 250, 0};
        const network::Packet oldNetwork{{0}, 1};
        const network::Packet newNetwork{{1, 0x5b, 7, 'A', 0, 0, 'h', 'a', 0, 0, 0}, 11};
        shots::Record shot{};
        shot.seq = 9;
        shot.boot = 41;
        shot.group = 1;
        shot.durationTenths = 81;
        const auto oldShot = shots::encode(shot);
        shot.seq += shots::capacity;
        shot.durationTenths = 72;
        shot.pulses = 67;
        const auto newShot = shots::encode(shot);
        require(store.writeScale(oldScale) && PreferenceHelper::writeNetwork(oldNetwork) && store.writeShot(9, oldShot),
                "seed complete legacy-compatible records");

        interrupt([&next](PreferenceHelper &p) { p.writeDoses(next); });
        interrupt([&newScale](PreferenceHelper &p) { p.writeScale(newScale); });
        interrupt([&newNetwork](PreferenceHelper &) { PreferenceHelper::writeNetwork(newNetwork); });
        interrupt([&newShot](PreferenceHelper &p) { p.writeShot(9, newShot); });
        for (const auto key : {PreferenceKey::TeaWaterMilliseconds, PreferenceKey::PulsesPerLitreGroupOne,
                               PreferenceKey::PulsesPerLitreGroupTwo, PreferenceKey::BackflushCycles, PreferenceKey::BootCount})
        {
            require(store.setULong(key, 7), "seed scalar record");
            interrupt([key](PreferenceHelper &p) { p.setULong(key, 3); });
            uint32_t value = 0;
            require(store.open() && store.readULong(key, value) == Read::Loaded && value == (committed ? 3u : 7u),
                    "scalar read after restart returns the old or new complete value");
            store.close();
        }

        PreferenceHelper reboot;
        DoseValues doses{};
        scale::Request scale{};
        shots::Bytes bytes{};
        require(reboot.open() && reboot.readDoses(doses) && doses == (committed ? next : DoseValues{0x10023, 0, 0, 17}) &&
                    reboot.readScale(scale) == Read::Loaded && scale == (committed ? newScale : oldScale) &&
                    reboot.readShot(9, bytes) == Read::Loaded && bytes == (committed ? newShot : oldShot),
                "each blob reloads as the entire old or new record");
        reboot.close();
        const auto network = PreferenceHelper::readNetwork();
        const auto &expected = committed ? newNetwork : oldNetwork;
        require(network.length == expected.length && !memcmp(network.bytes, expected.bytes, expected.length),
                "network reloads as an entire packet including zero bytes");
        require(testStorage.at("FM_P_L_S") == 0x10023 && testStorage.at("FM_P_R_D") == 17 &&
                    !testStorage.count("FM_P_L_D") && !testStorage.count("FM_P_R_S"),
                "firmware predating DOSES still sees its own pulse keys after edits to the new record");

        testStorage.erase("DOSES_SEEN"); // Simulate a pre-marker firmware image.
        testPowerCutKey = "DOSES_SEEN";
        interrupt([](PreferenceHelper &p) { VolumetricsHelper{p}.setup(); });
        testPowerCutKey.clear();
        require(bool(testStorage.count("DOSES_SEEN")) == committed, "power cuts can interrupt backfill itself");
        VolumetricsHelper afterMarkerCut{reboot};
        afterMarkerCut.setup();
        require(!afterMarkerCut.doseStorageFault() && testStorage.count("DOSES_SEEN") &&
                    afterMarkerCut.getFlowMeterSetting(Event::LEFT_SINGLE_ESPRESSO) == doses[0],
                "marker recovery never substitutes stale legacy doses");
    }
}

void doseMarkerFaults()
{
    StateMachineFixture machine;
    auto &store = machine.preferences;
    testStorage["FM_P_L_S"] = 41;
    testFailWriteKey = "DOSES_SEEN";
    machine.volumes.setup();
    require(machine.volumes.doseStorageFault() && testStoredDose(0) == 41 && !testStorage.count("DOSES_SEEN"),
            "interrupted migration keeps the durable record but reports the unconfirmed marker");
    machine.volumes.configureDoses({1, 9, 62, 0, 88, 0, 11, 0, 43, 0}, false);
    require(machine.volumes.doseStatus()[2] == 2 && machine.volumes.getFlowMeterSetting(Event::LEFT_SINGLE_ESPRESSO) == 0 &&
                testStoredDose(0) == 62 && !testStorage.count("DOSES_SEEN"), "do not acknowledge a save without a marker");
    testFailWriteKey.clear();
    testFailReadKey = "DOSES_SEEN";
    machine.volumes.setup();
    require(machine.volumes.doseStorageFault() && !testStorage.count("DOSES_SEEN"), "do not overwrite an unreadable marker");
    testFailReadKey.clear();
    testFailAckKey = "DOSES_SEEN";
    machine.volumes.setup();
    testFailAckKey.clear();
    require(machine.volumes.doseStorageFault() && testStorage.count("DOSES_SEEN"),
            "a marker with failed acknowledgement can be durable even though this load fails closed");
    machine.volumes.setup();
    require(!machine.volumes.doseStorageFault() && machine.volumes.getFlowMeterSetting(Event::LEFT_SINGLE_ESPRESSO) == 62,
            "the next load sees the durable marker and new record");

    // The NVS API may report a CRC-dropped blob as missing, not unreadable.
    testBlobs.erase("DOSES");
    testStorage.erase("DOSES");
    VolumetricsHelper cold{store};
    cold.setup();
    require(cold.doseStorageFault() && !cold.getFlowMeterSetting(Event::LEFT_SINGLE_ESPRESSO) &&
                testStorage.at("FM_P_L_S") == 41 && !testStorage.count("DOSES"), "the surviving marker blocks stale fallback");
    testFailReadKey = "DOSES_SEEN";
    cold.setup();
    testFailReadKey.clear();
    require(cold.doseStorageFault() && !testStorage.count("DOSES"), "an unreadable marker is not permission to migrate");
}

void corruptStorageIsIsolated()
{
    using diagnostics::Code;
    using diagnostics::Setting;
    using diagnostics::Severity;
    using diagnostics::journal;
    journal.clear();
    StateMachineFixture machine;
    auto &store = machine.preferences;
    require(machine.volumes.writeTeaWaterSetting(3000) && store.setULong(PreferenceKey::BackflushCycles, 6) &&
                store.setULong(PreferenceKey::PulsesPerLitreGroupOne, 321) && store.setULong(PreferenceKey::BootCount, 67),
            "seed independent settings");
    machine.volumes.setup();
    const scale::Request corruptScale{99};
    require(store.writeScale(corruptScale) && store.setULong(PreferenceKey::TeaWaterMilliseconds, 9000),
            "seed unreadable scale and temporarily unavailable tea records");
    testStorage["DOSES"] = 17; // Wrong NVS type, with a valid rollback key present.
    testStorage["FM_P_L_S"] = 181;
    testFailReadKey = "T_M";
    machine.volumes.setup();
    require(machine.volumes.getTeaWaterSetting() == 3000 && machine.volumes.backflushCycles() == 6,
            "unreadable tea retains its active duration without affecting backflush");
    testFailReadKey = "BF_CYCLES";
    machine.volumes.setup();
    require(machine.volumes.getTeaWaterSetting() == 9000 && machine.volumes.backflushCycles() == 6,
            "unreadable backflush count retains the active value while tea can recover");
    testFailReadKey = "FM_PPL_1";
    machine.volumes.setup();
    testFailReadKey.clear();
    require(machine.volumes.doseStatus()[13] == 65 && machine.volumes.doseStatus()[14] == 1,
            "unreadable calibration retains its active value");
    unsigned settings = 0;
    const auto &log = journal.entries();
    for (unsigned i = 0; i < log.size; ++i)
        if (log.events[i].code == Code::SettingsUnreadable && log.events[i].severity == Severity::Error)
            settings |= 1u << log.events[i].context;
    require(settings == ((1u << unsigned(Setting::CalibrationTwo)) - 1),
            "corrupt settings report their own error context without recording unrelated settings");
    machine.tick(Event::LEFT_SINGLE_ESPRESSO);
    require(!machine.state.groupOne.open() && !machine.volumes.getFlowMeterSetting(Event::LEFT_SINGLE_ESPRESSO) &&
                !testBlobs.count("DOSES") && testStorage.at("DOSES") == 17,
            "a corrupt record stays on flash and never revives stale doses");
    for (int group : activeGroups)
    {
        auto press = [&] { machine.tick(group == 1 ? Event::CONTINUOUS : Event::NONE,
                                       group == 2 ? Event::CONTINUOUS : Event::NONE); };
        const auto &state = group == 1 ? machine.state.groupOne : machine.state.groupTwo;
        press();
        require(state.open() && machine.state.outputs().pump(), "Continuous still dispenses with corrupt settings");
        machine.tick();
        press();
        require(!state.open() && !machine.state.outputs().pump(), "Continuous still stops the manual pour");
    }
    shots::Record good{};
    good.seq = 9;
    good.boot = 67;
    require(store.writeShot(9, shots::encode(good)), "seed a history record");
    testFailReadKey = "BOOTS";
    ShotHistory history;
    history.load(store);
    testFailReadKey.clear();
    require(history.entries().records[9].seq == 9 && history.entries().boot == 68 && testStorage.at("BOOTS") == 67,
            "unreadable boot counter survives startup and readable history remains usable");

    testNetworkBytes.clear();
    PreferenceHelper::Read networkRead;
    require(!PreferenceHelper::readNetwork(&networkRead).length && networkRead == PreferenceHelper::Read::Missing,
            "missing network stays disabled without a corruption report");
    testNetworkBytes.assign(424, 'x');
    require(!PreferenceHelper::readNetwork(&networkRead).length && networkRead == PreferenceHelper::Read::Unreadable &&
                testNetworkBytes.size() == 424, "oversized network stays isolated and is not reported missing");
    testNetworkBytes.clear();
}

void standaloneDeviceDrivers()
{
    const auto before = Serial.writes;
    testPinIsGpio[54] = false;
    testPinModes[54] = -1;
    DigitalOutput quiet(54, "test LED", true, {"LED", "On", "Off"}, false);
    require(!testPinIsGpio[54] && testPinModes[54] == -1, "a constructor must not touch the pin");
    quiet.setup();
    require(testPinModes[54] == OUTPUT && testPins[54] == HIGH && !quiet.isActive(),
            "an inverted output is inactive (HIGH) once set up");
    quiet.setActive(true);
    require(quiet.isActive() && testPins[54] == LOW, "silent output must still drive the pin");
    quiet.setActive(false);
    require(testPins[54] == HIGH && Serial.writes == before, "silent output must skip both transition logs");

    for (int inverted = 0; inverted < 2; ++inverted)
    {
        const int relayPin = 50 + inverted;
        const int solenoidPin = 52 + inverted;
        const int on = inverted ? LOW : HIGH;
        const int off = inverted ? HIGH : LOW;
        // Fresh pins after reset: unclaimed, output latch LOW. Inverted loads
        // are active LOW, so enabling the output before latching HIGH glitches.
        static int watchedPins[2];
        static int activeLevel;
        static bool glitched;
        watchedPins[0] = relayPin;
        watchedPins[1] = solenoidPin;
        activeLevel = on;
        glitched = false;
        for (int pin : watchedPins)
        {
            testPinIsGpio[pin] = false;
            testPinModes[pin] = INPUT;
            testPins[pin] = LOW;
        }
        testGpioChangeHook = [] {
            for (int pin : watchedPins)
                glitched |= testPinModes[pin] == OUTPUT && testPins[pin] == activeLevel;
        };
        Relay relay(relayPin, "test relay", inverted);
        Solenoid solenoid(solenoidPin, "test solenoid", inverted);
        require(!testPinIsGpio[relayPin] && !testPinIsGpio[solenoidPin] && testPinModes[relayPin] == INPUT &&
                    testPinModes[solenoidPin] == INPUT && testPins[relayPin] == LOW && testPins[solenoidPin] == LOW,
                "constructing a driver must not touch its pin");
        relay.setup();
        solenoid.setup();
        testGpioChangeHook = nullptr;
        const auto initialLogs = Serial.writes;
        std::atomic<unsigned> veto{1};
        const DigitalOutput::Permit permit{veto, millis(), 1000};
        relay.setEnabled(true, &permit);
        solenoid.setOpen(false, &permit);
        require(!relay.isEnabled() && testPins[relayPin] == off && testPins[solenoidPin] == off,
                "inhibition respects both polarities and never blocks closure");
        require(!glitched, "drivers must never drive their active level while starting up");
        require(testPinModes[relayPin] == OUTPUT && testPinModes[solenoidPin] == OUTPUT &&
                    !relay.isEnabled() && !solenoid.isOpen() &&
                    testPins[relayPin] == off && testPins[solenoidPin] == off,
                "drivers must initialize their independent outputs inactive");
        for (int repeat = 0; repeat < 2; ++repeat)
        {
            relay.setEnabled(true);
            solenoid.setOpen(true);
            require(relay.isEnabled() && solenoid.isOpen() &&
                        testPins[relayPin] == on && testPins[solenoidPin] == on,
                    "enabled drivers must report active and drive their configured polarity");
        }
        for (int repeat = 0; repeat < 2; ++repeat)
        {
            relay.setEnabled(false);
            solenoid.setOpen(false);
            require(!relay.isEnabled() && !solenoid.isOpen() &&
                        testPins[relayPin] == off && testPins[solenoidPin] == off,
                    "disabled drivers must report inactive and drive their configured polarity");
        }
        require(Serial.writes == initialLogs + 4, "relay and solenoid must log each transition once by default");
        require(Serial.lastLine == "[HW] [loopTask] Solenoid: Close test solenoid\n", "identify hardware and calling task");
    }
}
