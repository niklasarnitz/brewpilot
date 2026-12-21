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
    require(!testBlobs.count("DOSE_CFG") && !volumes.getFlowMeterSetting(doses[0]), "never migrate a partial read");
    testFailWrite = true;
    volumes.setup();
    testFailWrite = false;
    require(!testBlobs.count("DOSE_CFG"), "failed migration leaves only legacy keys");
    for (unsigned i = 0; i < 4; ++i)
        require(volumes.getFlowMeterSetting(doses[i]) == values[i], "each stored dose key must load independently");
    require(volumes.getTeaWaterSetting() == 5050, "stored tea key must load independently");

    volumes.setup();
    require(testBlobs.at("DOSE_CFG").size() == 152 && testBlobs.at("DOSE_CFG")[0] == 1, "retry migration to the shared snapshot");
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

    testFailReadKey = "DOSE_CFG";
    reboot.setup();
    testFailReadKey.clear();
    require(reboot.setDose(0, 888, false) == 2, "never overwrite unreadable siblings");
    reboot.configureDoses({1, 2, 10, 0}, false);
    require(reboot.doseStatus()[2] == 3, "blank fields cannot clear known targets");
    testBlobs.at("DOSE_CFG")[0] = 2;
    VolumetricsHelper unknown{preferences};
    unknown.setup();
    require(!unknown.getFlowMeterSetting(doses[0]), "an unknown version must not revive legacy settings");
    testBlobs.at("DOSE_CFG").resize(8);
    reboot.setup();
    require(reboot.getFlowMeterSetting(doses[0]) == 111, "a truncated record preserves active doses");
    reboot.configureDoses({1, 1, 111, 0, 212, 0, 57, 1, 158, 1}, false);
    require(reboot.doseStatus()[2] == 2 && testBlobs.at("DOSE_CFG").size() == 8,
            "even a complete legacy request cannot replace unknown names and mode");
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
    const auto startupStorage = testStorage;
    const auto startupBlobs = testBlobs;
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
    require(testStorage == startupStorage && testBlobs == startupBlobs,
            "invalid settings must not change NVS");

    require(volumes.writeFlowMeterSetting(Event::LEFT_SINGLE_ESPRESSO, 71), "seed active dose");
    require(volumes.writeTeaWaterSetting(8000), "seed active tea");
    require(preferences.writeDoseSettings({DoseMode::Volumetric, {99, 0, 0, 0}}) == PreferenceHelper::DoseWrite::Saved,
            "change stored dose independently");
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
        require(bool(testBlobs.count("DOSE_CFG")) == committed && !testStorage.count("DOSE_CFG_SEEN"),
                "the marker is never written before the first record is acknowledged");
        PreferenceHelper store;
        VolumetricsHelper migrated{store};
        migrated.setup();
        require(testStoredDose(0) == 0x10023 && testStoredDose(1) == 0 && testStoredDose(2) == 0 &&
                    testStoredDose(3) == 17 && testStorage.at("FM_P_L_S") == 0x10023 &&
                    testStorage.at("FM_P_R_D") == 17 && migrated.getTeaWaterSetting() == 2300 && testStorage.count("DOSE_CFG_SEEN"),
                "a reboot retries an interrupted migration and retains unprogrammed buttons and rollback keys");

        require(migrated.dose.setName(3, "Long black", false) == 0, "name a physical button before the cut");
        const auto names = migrated.dose.settings().names;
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
        shot.id = 0x123456780000002a;
        const auto newShot = shots::encodeStored(shot);
        require(PreferenceHelper::writeNetwork(oldNetwork) && store.writeShot(9, oldShot.data(), oldShot.size()),
                "seed independent settings and a legacy shot");

        interrupt([&migrated](PreferenceHelper &) { migrated.dose.setMode(DoseMode::BrewByWeight, true, false); });
        interrupt([&newNetwork](PreferenceHelper &) { PreferenceHelper::writeNetwork(newNetwork); });
        interrupt([&newShot](PreferenceHelper &p) { p.writeShot(9, newShot.data(), newShot.size()); });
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
        DoseSettings doses{};
        shots::Record record{};
        require(reboot.open() && reboot.readDoseSettings(doses) == Read::Loaded &&
                    doses.targets == (committed ? DoseValues{} : DoseValues{0x10023, 0, 0, 17}) && doses.names == names &&
                    doses.mode == (committed ? DoseMode::BrewByWeight : DoseMode::Volumetric) &&
                    reboot.readShot(9, record) == Read::Loaded && record.id == (committed ? shot.id : 9) &&
                    shots::encode(record) == (committed ? shots::encode(shot) : oldShot),
                "each blob reloads as the entire old or new record");
        reboot.close();
        const auto network = PreferenceHelper::readNetwork();
        const auto &expected = committed ? newNetwork : oldNetwork;
        require(network.length == expected.length && !memcmp(network.bytes, expected.bytes, expected.length),
                "network reloads as an entire packet including zero bytes");
        require(testStorage.at("FM_P_L_S") == 0x10023 && testStorage.at("FM_P_R_D") == 17 &&
                    !testStorage.count("FM_P_L_D") && !testStorage.count("FM_P_R_S"),
                "firmware predating DOSES still sees its own pulse keys after edits to the new record");

        testStorage.erase("DOSE_CFG_SEEN"); // Simulate a cut after the snapshot was published.
        testPowerCutKey = "DOSE_CFG_SEEN";
        interrupt([](PreferenceHelper &p) { VolumetricsHelper{p}.setup(); });
        testPowerCutKey.clear();
        require(bool(testStorage.count("DOSE_CFG_SEEN")) == committed, "power cuts can interrupt backfill itself");
        VolumetricsHelper afterMarkerCut{reboot};
        afterMarkerCut.setup();
        require(afterMarkerCut.dose.ready() && testStorage.count("DOSE_CFG_SEEN") &&
                    afterMarkerCut.dose.settings().targets == doses.targets,
                "marker recovery never substitutes stale legacy doses");
    }
}

void doseMarkerFaults()
{
    StateMachineFixture machine;
    auto &store = machine.preferences;
    testStorage["FM_P_L_S"] = 41;
    testFailWriteKey = "DOSE_CFG_SEEN";
    machine.volumes.setup();
    require(machine.volumes.dose.ready() && testStoredDose(0) == 41 && !testStorage.count("DOSE_CFG_SEEN"),
            "interrupted migration still serves the identical legacy dose");
    machine.volumes.configureDoses({1, 9, 62, 0, 88, 0, 11, 0, 43, 0}, false);
    require(machine.volumes.doseStatus()[2] == 2 && machine.volumes.getFlowMeterSetting(Event::LEFT_SINGLE_ESPRESSO) == 41 &&
                testStoredDose(0) == 62 && !testStorage.count("DOSE_CFG_SEEN") && !machine.volumes.dose.ready(),
            "do not acknowledge a save without a marker");
    machine.tick(Event::NONE, Event::NONE, false, 5000);
    require(machine.volumes.dose.ready() && machine.volumes.getFlowMeterSetting(Event::LEFT_SINGLE_ESPRESSO) == 62 &&
                machine.volumes.doseStatus()[2] == 2 && !testStorage.count("DOSE_CFG_SEEN"),
            "readable snapshot wins even when idle backfill fails; keep the original reply");
    testFailWriteKey.clear();
    testFailReadKey = "DOSE_CFG_SEEN";
    machine.volumes.setup();
    require(machine.volumes.dose.ready() && !testStorage.count("DOSE_CFG_SEEN"),
            "do not overwrite an unreadable marker or discard readable targets");
    testFailReadKey.clear();
    testFailAckKey = "DOSE_CFG_SEEN";
    machine.volumes.setup();
    testFailAckKey.clear();
    require(machine.volumes.dose.ready() && testStorage.count("DOSE_CFG_SEEN"),
            "a durable marker with failed acknowledgement cannot hide a readable snapshot");
    machine.volumes.setup();
    require(machine.volumes.dose.ready() && machine.volumes.getFlowMeterSetting(Event::LEFT_SINGLE_ESPRESSO) == 62,
            "the next load sees the durable marker and new record");

    // The NVS API may report a CRC-dropped blob as missing, not unreadable.
    testBlobs.erase("DOSE_CFG");
    testStorage.erase("DOSE_CFG");
    VolumetricsHelper cold{store};
    cold.setup();
    require(!cold.dose.ready() && !cold.getFlowMeterSetting(Event::LEFT_SINGLE_ESPRESSO) &&
                testStorage.at("FM_P_L_S") == 41 && !testBlobs.count("DOSE_CFG"), "the surviving marker blocks stale fallback");
    testFailReadKey = "DOSE_CFG_SEEN";
    cold.setup();
    testFailReadKey.clear();
    require(!cold.dose.ready() && !testBlobs.count("DOSE_CFG"), "an unreadable marker is not permission to migrate");
}

void legacyDoseMigration()
{
    for (uint8_t mode : {0, 1, 2})
    {
        StateMachineFixture m;
        const scale::Request legacy{1, 98, mode, 143, 0, 0, 0, 17, 1, 221, 0};
        testStorage["SCALE"] = legacy.size();
        testScaleBytes.assign(legacy.begin(), legacy.end());
        const std::string pulseBlob{"\x01\x12\x34\x56\x78\0\0\0\0\0\0\0\0\x97\0\0\0", 17};
        testBlobs["DOSES"] = pulseBlob;
        testStorage["DOSES"] = pulseBlob.size();
        testStorage["DOSES_SEEN"] = 1;
        testStorage["FM_P_L_S"] = 42;
        m.volumes.setup();
        const auto active = mode == 1 ? DoseMode::BrewByWeight : DoseMode::Volumetric;
        const auto oldTargets = mode == 1 ? DoseValues{143, 0, 273, 221} : DoseValues{0x78563412, 0, 0, 151};
        const auto &settings = m.volumes.dose.settings();
        require(settings.mode == active && settings.targets == oldTargets && testBlobs.count("DOSE_CFG"),
                "migrate only active targets, preserving partial programming and raw pulses");
        const auto next = mode == 1 ? DoseMode::Volumetric : DoseMode::BrewByWeight;
        const auto select = [&](DoseMode value) { return m.volumes.dose.setMode(value, true, false); };
        require(select(next) == 0 && select(active) == 0 && settings.targets == DoseValues{}, "returning never restores a legacy set");
        VolumetricsHelper reboot{m.preferences};
        reboot.setup();
        require(reboot.dose.settings().targets == DoseValues{} && testBlobs.at("DOSES") == pulseBlob &&
                    testScaleBytes == std::string(legacy.begin(), legacy.end()) && testStorage.at("FM_P_L_S") == 42,
                "reboot uses the cleared snapshot while rollback data stays intact");
    }

    StateMachineFixture m;
    testStorage["DOSES_SEEN"] = 1;
    testStorage["FM_P_L_S"] = 42;
    m.volumes.setup();
    require(!m.volumes.dose.ready(), "a lost legacy blob must not restore a stale scalar dose");
    testStorage["DOSES"] = 17;
    testBlobs["DOSES"] = std::string(17, '\x02');
    m.volumes.setup();
    require(!m.volumes.dose.ready() && !testBlobs.count("DOSE_CFG"), "an unsupported legacy version must stay untouched");

    for (const auto invalid : {scale::Request{1, 0, 3}, scale::Request{1, 0, 1, 9}, scale::Request{1, 0, 1, 0xff, 0xff}})
    {
        testStorage["SCALE"] = invalid.size();
        testScaleBytes.assign(invalid.begin(), invalid.end());
        m.volumes.setup();
        require(!m.volumes.dose.ready() && m.volumes.dose.setName(0, "Unsafe", false) == 2 &&
                    !testBlobs.count("DOSE_CFG"), "unknown legacy modes or targets cannot create a new snapshot");
    }

    for (const auto &corrupt : {DoseSettings{DoseMode(3), {}}, DoseSettings{DoseMode::BrewByWeight, {1001, 0, 0, 0}}})
    {
        require(m.preferences.writeDoseSettings(corrupt) == PreferenceHelper::DoseWrite::Saved,
                "inject a structurally complete but invalid snapshot");
        m.volumes.setup();
        require(!m.volumes.dose.ready(), "a new-format snapshot also validates mode and active weights");
    }
}

void unconfirmedModeCommit()
{
    for (const bool durable : {false, true})
    {
        StateMachineFixture m;
        const auto before = durable ? DoseMode::BrewByWeight : DoseMode::Volumetric;
        const auto after = durable ? DoseMode::Volumetric : DoseMode::BrewByWeight;
        if (durable)
        {
            require(m.volumes.dose.setMode(before, true, false) == 0, "confirm weight mode");
            require(m.volumes.dose.setWeightTarget(0, 170, false) == 0, "seed a saved weight target");
        }
        else
            require(m.volumes.setDose(0, 17, false) == 0, "seed a saved pulse target");
        m.volumes.configureScale({2, 33, 0}, false);
        if (durable)
            testFailAckKey = "DOSE_CFG";
        else
            testFailWriteKey = "DOSE_CFG";
        require(m.volumes.dose.setMode(after, true, false) == 2 && m.volumes.dose.settings().mode == before,
                "an unconfirmed commit must not apply a new mode to RAM");
        testFailAckKey.clear();
        testFailWriteKey.clear();
        require(m.volumes.scaleStatus()[1] == 33 && m.volumes.scaleStatus()[2] == 0, "mode failure preserves the previous BLE reply");
        require(m.volumes.dose.ready() == !durable, "an unchanged readback stays usable, an ambiguous write blocks edits");
        m.tick(Event::LEFT_SINGLE_ESPRESSO);
        require(m.state.outputs().pump() == !durable, "preset runs only when the previous mode is confirmed");
        m.tick(Event::CONTINUOUS);
        require(m.state.outputs().pump() == durable, "manual water can start or stop in both storage states");
        if (durable)
        {
            require(m.volumes.dose.setWeightTarget(1, 185, false) == 2, "never write a stale partial update");
            m.tick(Event::NONE, Event::NONE, false, 5000);
            require(!m.volumes.dose.ready() && m.volumes.dose.settings().mode == before, "live water postpones the retry");
            m.tick(Event::CONTINUOUS);
            require(m.volumes.dose.ready() && m.volumes.dose.settings().mode == after && m.volumes.dose.settings().targets == DoseValues{},
                    "an idle reload reconciles the durable mode and cleared targets together");
        }
        VolumetricsHelper reboot{m.preferences};
        reboot.setup();
        require(reboot.dose.settings().mode == DoseMode::Volumetric &&
                    reboot.dose.settings().targets == (durable ? DoseValues{} : DoseValues{17, 0, 0, 0}),
                "reboot resolves the mode and all targets together");
    }
}

void doseRecoveryAndRepair()
{
    StateMachineFixture m;
    auto &store = m.preferences;
    require(m.volumes.setDose(1, 57, false) == 0, "seed a durable pulse target");
    testFailOpen = true;
    m.volumes.setup();
    m.tick(Event::NONE, Event::NONE, false, 5000);
    testFailOpen = false;
    m.tick(Event::NONE, Event::NONE, false, 4999);
    require(!m.volumes.dose.ready(), "a failed open waits another five seconds before retrying");
    m.tick(Event::NONE, Event::NONE, false, 1);
    require(m.volumes.dose.ready() && m.volumes.dose.settings().targets == DoseValues{0, 57, 0, 0},
            "retry a boot open failure without rebooting");

    m.volumes.queueLearnedDose(Event::LEFT_SINGLE_ESPRESSO, 219);
    testFailAckKey = "DOSE_CFG";
    testFailReadKey = "DOSE_CFG";
    m.save();
    testFailAckKey.clear();
    testFailReadKey.clear();
    require(!m.volumes.dose.ready() && m.volumes.dose.settings().targets == DoseValues{0, 57, 0, 0} &&
                m.volumes.dose.repair({}, true, false) == 2,
            "a learned write with no readback blocks edits and cannot be repaired before retrying");
    m.tick(Event::NONE, Event::NONE, false, 5000);
    require(m.volumes.dose.ready() && m.volumes.dose.settings().targets == DoseValues{219, 57, 0, 0},
            "an idle read recovers the learned dose if it reached storage");

    testBlobs["DOSE_CFG"] = "truncated";
    testBlobs["DOSE_CFG_SEEN"] = "wrong type";
    m.volumes.setup();
    DoseSettings replacement{DoseMode::BrewByWeight, {0, 183, 0, 349}, {{{'S', 'h', 'o', 'r', 't'}}}};
    require(m.volumes.dose.repair(replacement, false, false) == 3 &&
                m.volumes.dose.repair(replacement, true, true) == 1 &&
                testBlobs.at("DOSE_CFG") == "truncated", "repair requires confirmation and idle water outputs");
    require(m.volumes.programming.claim(ProgrammingTarget::GROUP_ONE), "reserve the keypad");
    require(m.volumes.dose.repair(replacement, true, false) == 1, "repair respects programming reservations");
    m.volumes.programming.release(ProgrammingTarget::GROUP_ONE);
    auto invalid = replacement;
    invalid.mode = DoseMode(3);
    require(m.volumes.dose.repair(invalid, true, false) == 3, "repair rejects unknown modes");
    invalid = replacement;
    invalid.targets[1] = 1001;
    require(m.volumes.dose.repair(invalid, true, false) == 3, "repair rejects out-of-range weights");
    invalid = replacement;
    invalid.names[3][7] = 'x';
    require(m.volumes.dose.repair(invalid, true, false) == 3, "repair rejects hidden bytes after a name terminator");
    testFailOpen = true;
    require(m.volumes.dose.repair(replacement, true, false) == 2 && !m.volumes.dose.ready() &&
                m.volumes.dose.settings().targets == DoseValues{219, 57, 0, 0}, "failed repair preserves last readable settings");
    testFailOpen = false;
    require(m.volumes.dose.repair(replacement, true, false) == 0 && m.volumes.dose.ready() &&
                m.volumes.dose.settings() == replacement && !testBlobs.count("DOSE_CFG_SEEN"), "repair replaces the entire snapshot and marker");
    require(m.volumes.dose.repair({}, true, false) == 2, "repair cannot replace a healthy snapshot");
    VolumetricsHelper reboot{store};
    reboot.setup();
    require(reboot.dose.settings() == replacement, "the complete repair survives reboot");

    const auto writes = testBlobWrites;
    require(m.volumes.dose.setWeightTarget(1, 183, false) == 0 && m.volumes.dose.setName(0, "Short", false) == 0 &&
                testBlobWrites == writes, "unchanged targets and names skip flash");
    testFailAckKey = "DOSE_CFG";
    m.volumes.configureScale({1, 91, 1, 211, 0, 173, 0, 99, 0, 43, 1}, false);
    testFailAckKey.clear();
    require(m.volumes.scaleStatus()[2] == 2 && !m.volumes.dose.ready() && m.volumes.dose.settings() == replacement &&
                m.volumes.dose.setName(1, "Stale", false) == 2, "ambiguous weight edit blocks all stale partial writes");
    m.tick(Event::NONE, Event::NONE, false, 5000);
    require(m.volumes.dose.ready() && m.volumes.scaleStatus()[1] == 91 && m.volumes.scaleStatus()[2] == 2 &&
                m.volumes.dose.settings().targets == DoseValues{211, 173, 99, 299} && m.volumes.dose.settings().names == replacement.names,
            "recovery reconciles the new weight snapshot without rewriting the BLE reply");
}

void teaAndCalibrationRecovery()
{
    for (const bool learnTea : {false, true})
    {
        StateMachineFixture m;
        testStorage["T_M"] = 3100;
        testStorage["FM_PPL_1"] = 4321;
        testStorage["FM_PPL_2"] = 1234;
        const auto calibration = [&](unsigned group) {
            const auto status = m.volumes.doseStatus();
            return status[11 + 2 * group] | (status[12 + 2 * group] << 8);
        };
        testFailOpen = true;
        m.volumes.setup();
        m.tick(Event::NONE, Event::NONE, false, 5000); // The first retry also fails.
        testFailOpen = false;
        if (learnTea)
        {
            m.volumes.queueLearnedTea(1700);
            m.save();
            require(testStorage.at("T_M") == 1700, "a new tea duration can be learned before recovery");
            testFailReadKey = "T_M"; // Recovery has no reason to read an already confirmed edit.
            diagnostics::journal.clear();
        }
        else
            require(m.volumes.saveCleaningSettings({8000, 123, 17, 12}, false) == backflush::Result::Saved,
                    "saving cleaning settings must not cancel outstanding tea and calibration recovery");
        m.tick(Event::NONE, Event::NONE, false, 4999);
        require(calibration(1) == 0 && calibration(2) == 0, "failed recovery waits another five seconds");
        m.tick(Event::CONTINUOUS, Event::NONE, false, 1);
        require(calibration(1) == 0 && calibration(2) == 0, "active water postpones recovery");
        m.tick(Event::CONTINUOUS);
        require(calibration(1) == 4321 && calibration(2) == 1234, "idle recovery restores both calibration slots");
        require(m.volumes.getTeaWaterSetting() == (learnTea ? 1700u : 3100u),
                "idle recovery restores saved tea or retains the new learned duration");
        if (learnTea)
        {
            const auto &entries = diagnostics::journal.entries();
            for (size_t i = 0; i < entries.size; ++i)
                require(entries.events[i].code != diagnostics::Code::SettingsUnreadable ||
                            entries.events[i].context != uint8_t(diagnostics::Setting::Tea),
                        "recovery skips the already confirmed tea duration");
            testFailReadKey.clear();
        }
        m.tick(Event::NONE, Event::NONE, true);
        require(m.state.outputs().tea, "normal tea works after idle recovery without rebooting");
    }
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
    require(store.setULong(PreferenceKey::TeaWaterMilliseconds, 9000), "seed temporarily unavailable tea record");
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
    require(settings == ((1u << unsigned(Setting::Doses)) | (1u << unsigned(Setting::Tea)) |
                         (1u << unsigned(Setting::Backflush)) | (1u << unsigned(Setting::CalibrationOne))),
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
    const auto bytes = shots::encode(good);
    require(store.writeShot(9, bytes.data(), bytes.size()), "seed a history record");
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
        std::atomic<unsigned> otherVeto{0};
        const DigitalOutput::Permit alternate{otherVeto, millis(), 1000};
        const DigitalOutput::Permit either{veto, millis() - 1000, 1000, &alternate};
        relay.setEnabled(true, &either);
        require(relay.isEnabled(), "a live permit can replace an inhibited permit");
        veto = 0;
        relay.setEnabled(true, &either);
        require(relay.isEnabled(), "a live permit can replace an expired permit");
        otherVeto = 1;
        relay.setEnabled(true, &either);
        require(!relay.isEnabled() && testPins[relayPin] == off, "the pump needs at least one valid permit");
        const DigitalOutput::Permit fresh{veto, millis(), 1000, &alternate};
        relay.setEnabled(true, &fresh);
        require(relay.isEnabled() && testPins[relayPin] == on, "a failed alternate cannot veto the primary permit");
        relay.setEnabled(false);
    }
}
