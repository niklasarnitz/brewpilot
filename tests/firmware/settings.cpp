#include "StateMachineFixture.h"
#include "Scenarios.h"
#include "drivers/Relay.h"
#include "drivers/Solenoid.h"
#include "storage/Diagnostics.h"

void settingsKeyMapping()
{
    testStorage.clear();
    testBlobs.clear();
    testFailOpen = testFailWrite = false;
    const Event doses[] = {Event::LEFT_SINGLE_ESPRESSO, Event::LEFT_DOUBLE_ESPRESSO,
                           Event::RIGHT_SINGLE_ESPRESSO, Event::RIGHT_DOUBLE_ESPRESSO};
    const DoseValues values{101, 202, 303, 404};
    testStorage["T_M"] = 5050;

    PreferenceHelper preferences;
    require(preferences.writeDoseSettings({DoseMode::Volumetric, values}) == PreferenceHelper::DoseWrite::Saved,
            "seed the active dose snapshot");
    VolumetricsHelper volumes{preferences};
    volumes.setup();
    for (unsigned i = 0; i < 4; ++i)
        require(pulseTarget(volumes, doses[i]) == values[i], "load each stored preset into its own slot");
    require(volumes.getTeaWaterSetting() == 5050, "stored tea key must load independently");

    require(testBlobs.at("DOSE_CFG").size() == 192 && testBlobs.at("DOSE_CFG")[0] == 2,
            "even settings with no learned corrections use the complete v2 snapshot");
    const auto keys = testStorage;
    for (unsigned i = 0; i < 4; ++i)
    {
        require(volumes.dose.setTarget(Preset(doses[i]), DoseMode::Volumetric, values[i] + 10, false) == 0, "each dose must be writable");
        require(testStorage == keys, "dose writes use the same record and leave other keys alone");
        for (unsigned j = 0; j < 4; ++j)
            require(testStoredDose(j) == values[j] + (j <= i ? 10 : 0), "only the requested target changes");
    }
    VolumetricsHelper reboot{preferences};
    reboot.setup();
    for (unsigned i = 0; i < 4; ++i)
        require(pulseTarget(reboot, doses[i]) == values[i] + 10, "the four distinct presets survive reboot");
    require(reboot.dose.settings().corrections[0][0].empty(), "reading a full-width record does not invent learned samples");

    testFailReadKey = "DOSE_CFG";
    reboot.setup();
    testFailReadKey.clear();
    require(reboot.dose.setTarget(Preset(0), DoseMode::Volumetric, 888, false) == 2, "never overwrite unreadable siblings");
    testBlobs.at("DOSE_CFG")[0] = 3;
    VolumetricsHelper unknown{preferences};
    unknown.setup();
    require(!unknown.dose.ready() && !pulseTarget(unknown, doses[0]), "an unknown version cannot enable presets");
    testBlobs.at("DOSE_CFG").resize(8);
    reboot.setup();
    require(pulseTarget(reboot, doses[0]) == 111, "a truncated record preserves active doses");
    require(reboot.dose.setTargets(DoseMode::Volumetric, {111, 212, 313, 414}) == 2 && testBlobs.at("DOSE_CFG").size() == 8,
            "a complete target edit cannot replace unknown names and mode");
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
    PreferenceHelper::Read networkRead;
    require(!PreferenceHelper::readNetwork(&networkRead).length && networkRead == PreferenceHelper::Read::Unavailable &&
                !PreferenceHelper::writeNetwork(off), "network open failure is unavailable, not a missing namespace");
    testFailOpen = false;
    testFailReadKey = "config";
    require(!PreferenceHelper::readNetwork(&networkRead).length && networkRead == PreferenceHelper::Read::Unavailable &&
                testNetworkBytes.size() == broker.length, "a blob access failure preserves the network record");
    testFailReadKey.clear();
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
    testBlobs.clear();
    testFailOpen = testFailWrite = false;
    PreferenceHelper preferences;
    using Read = PreferenceHelper::Read;
    DoseSettings snapshot{DoseMode::Timed, {321, 0, 0, 0}};
    require(preferences.readDoseSettings(snapshot) == Read::Unavailable && snapshot.targets[0] == 321,
            "a closed handle cannot establish absence or replace the readback");
    require(preferences.open() && preferences.readDoseSettings(snapshot) == Read::Loaded && snapshot == DoseSettings{} &&
                !testBlobs.count("DOSE_CFG"), "confirmed absence enables setup without publishing defaults");
    testFailReadKey = "DOSE_CFG";
    require(preferences.readDoseSettings(snapshot) == Read::Unavailable, "an NVS lookup error does not establish absence");
    testFailReadKey.clear();
    testStorage["DOSE_CFG"] = 0;
    require(preferences.readDoseSettings(snapshot) == Read::Unreadable, "a wrong-type key is present and needs repair");
    testStorage.erase("DOSE_CFG");
    preferences.close();
    {
        PreferenceHelper other;
        uint32_t untouched = 42;
        require(other.open() && preferences.readULong(PreferenceKey::TeaWaterMilliseconds, untouched) == Read::Unavailable &&
                    untouched == 42 && preferences.readDoseSettings(snapshot) == Read::Unavailable,
                "opening another handle cannot revive a closed one");
    }
    VolumetricsHelper volumes{preferences};
    volumes.setup();
    ShotHistory history;
    history.load(preferences);
    const auto startupStorage = testStorage;
    const auto startupBlobs = testBlobs;
    require(pulseTarget(volumes, Event::LEFT_SINGLE_ESPRESSO) == 0 &&
                volumes.getTeaWaterSetting() == 0, "missing keys must load default zero values");
    uint32_t scalar = 77;
    require(preferences.readULong(PreferenceKey::INVALID, scalar) == Read::Unreadable && scalar == 77,
            "invalid key must leave the destination untouched");
    require(!preferences.setULong(PreferenceKey::INVALID, 123), "invalid preference key must not save");
    for (Event event : {Event::CONTINUOUS, Event::CONTINUOUS_HELD, Event::AUTO_BACKFLUSH, Event::NONE})
        require(volumes.dose.setTarget(Preset(event), DoseMode::Volumetric, 123, false) != 0, "non-dose events must not save a dose");
    require(testStorage == startupStorage && testBlobs == startupBlobs,
            "invalid settings must not change NVS");

    require(volumes.dose.setTarget(Preset(Event::LEFT_SINGLE_ESPRESSO), DoseMode::Volumetric, 71, false) == 0, "seed active dose");
    require(volumes.writeTeaWaterSetting(8000), "seed active tea");
    require(preferences.writeDoseSettings({DoseMode::Volumetric, {99, 0, 0, 0}}) == PreferenceHelper::DoseWrite::Saved,
            "change stored dose independently");
    testStorage["T_M"] = 9000;
    testFailOpen = true;
    volumes.setup();
    require(pulseTarget(volumes, Event::LEFT_SINGLE_ESPRESSO) == 71 &&
                volumes.getTeaWaterSetting() == 8000, "failed NVS load must preserve active settings");
    ShotHistory unreadable;
    unreadable.load(preferences);
    require(unreadable.entries().boot == 0 && testStorage.at("BOOTS") == 1,
            "a shot history that cannot be read counts no boot");
    PreferenceHelper freshPreferences;
    VolumetricsHelper fresh{freshPreferences};
    fresh.setup();
    require(pulseTarget(fresh, Event::LEFT_SINGLE_ESPRESSO) == 0 &&
                fresh.getTeaWaterSetting() == 0, "failed initial load must leave default settings");
    testFailOpen = false;
    volumes.setup();
    require(pulseTarget(volumes, Event::LEFT_SINGLE_ESPRESSO) == 99 &&
                volumes.getTeaWaterSetting() == 9000, "load must recover after NVS becomes available");
}

void persistencePowerCuts()
{
    using Read = PreferenceHelper::Read;
    for (const auto cut : {PowerCut::BeforeCommit, PowerCut::AfterCommit})
    {
        testStorage = {{"T_M", 2300}};
        testBlobs.clear();
        const DoseSettings first{DoseMode::Volumetric, {0x10023, 0, 0, 17}};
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
        interrupt([&](PreferenceHelper &store) { store.writeDoseSettings(first); });
        require(bool(testBlobs.count("DOSE_CFG")) == committed && !testStorage.count("DOSE_CFG_SEEN"),
                "the marker is never written before the first record is acknowledged");
        PreferenceHelper store;
        VolumetricsHelper reloaded{store};
        reloaded.setup();
        require(reloaded.dose.settings() == (committed ? first : DoseSettings{}) && reloaded.getTeaWaterSetting() == 2300 &&
                    bool(testStorage.count("DOSE_CFG_SEEN")) == committed,
                "a reboot loads the committed snapshot and backfills its marker, or stays unprogrammed");
        if (!committed)
            require(reloaded.dose.setTargets(first.mode, first.targets) == 0, "program the presets again after a cut before commit");

        require(reloaded.dose.setName(Preset::RightDouble, "Long black", false) == 0, "name a physical button before the cut");
        const auto names = reloaded.dose.settings().names;
        const network::Packet oldNetwork{{0}, 1};
        const network::Packet newNetwork{{1, 0x5b, 7, 'A', 0, 0, 'h', 'a', 0, 0, 0}, 11};
        shots::Record shot{};
        shot.seq = 9;
        shot.boot = 41;
        shot.group = 1;
        shot.durationTenths = 81;
        constexpr shots::Id oldId = 0x1234567700000019;
        shot.id = oldId;
        const auto oldShot = shots::encodeStored(shot);
        shot.seq += shots::capacity;
        shot.durationTenths = 72;
        shot.pulses = 67;
        shot.id = 0x123456780000002a;
        const auto newShot = shots::encodeStored(shot);
        require(PreferenceHelper::writeNetwork(oldNetwork) && store.writeShot(9, oldShot),
                "seed independent settings and a durable shot");

        interrupt([&reloaded](PreferenceHelper &) { reloaded.dose.setMode(DoseMode::BrewByWeight, true, false); });
        interrupt([&newNetwork](PreferenceHelper &) { PreferenceHelper::writeNetwork(newNetwork); });
        interrupt([&newShot](PreferenceHelper &p) { p.writeShot(9, newShot); });
        for (const auto key : {PreferenceKey::TeaWaterMilliseconds, PreferenceKey::PulsesPerLitreGroupOne,
                               PreferenceKey::PulsesPerLitreGroupTwo, PreferenceKey::BootCount})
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
                    reboot.readShot(9, record) == Read::Loaded && record.id == (committed ? shot.id : oldId) &&
                    shots::encodeStored(record) == (committed ? newShot : oldShot),
                "each blob reloads as the entire old or new record");
        reboot.close();
        const auto network = PreferenceHelper::readNetwork();
        const auto &expected = committed ? newNetwork : oldNetwork;
        require(network.length == expected.length && !memcmp(network.bytes, expected.bytes, expected.length),
                "network reloads as an entire packet including zero bytes");
        testStorage.erase("DOSE_CFG_SEEN"); // Simulate a cut after the snapshot was published.
        testPowerCutKey = "DOSE_CFG_SEEN";
        interrupt([](PreferenceHelper &p) { VolumetricsHelper{p}.setup(); });
        testPowerCutKey.clear();
        require(bool(testStorage.count("DOSE_CFG_SEEN")) == committed, "power cuts can interrupt backfill itself");
        VolumetricsHelper afterMarkerCut{reboot};
        afterMarkerCut.setup();
        require(afterMarkerCut.dose.ready() && testStorage.count("DOSE_CFG_SEEN") &&
                    afterMarkerCut.dose.settings().targets == doses.targets,
                "marker recovery keeps the committed preset snapshot");
    }
}

void doseMarkerFaults()
{
    StateMachineFixture machine;
    auto &store = machine.preferences;
    testFailWriteKey = "DOSE_CFG_SEEN";
    require(store.writeDoseSettings({DoseMode::Volumetric, {41, 0, 0, 0}}) == PreferenceHelper::DoseWrite::Uncertain,
            "the snapshot can commit before its marker");
    machine.volumes.setup();
    require(machine.volumes.dose.ready() && testStoredDose(0) == 41 && !testStorage.count("DOSE_CFG_SEEN"),
            "a committed snapshot stays readable while its publication marker cannot be backfilled");
    require(machine.volumes.dose.setTargets(DoseMode::Volumetric, {62, 88, 11, 43}) == 2 && pulseTarget(machine.volumes, Event::LEFT_SINGLE_ESPRESSO) == 41 &&
                testStoredDose(0) == 62 && !testStorage.count("DOSE_CFG_SEEN") && !machine.volumes.dose.ready(),
            "do not acknowledge a save without a marker");
    machine.tick(Event::NONE, Event::NONE, false, 5000);
    require(machine.volumes.dose.ready() && pulseTarget(machine.volumes, Event::LEFT_SINGLE_ESPRESSO) == 62 &&
                !testStorage.count("DOSE_CFG_SEEN"),
            "readable snapshot wins even when idle backfill fails");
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
    require(machine.volumes.dose.ready() && pulseTarget(machine.volumes, Event::LEFT_SINGLE_ESPRESSO) == 62,
            "the next load sees the durable marker and new record");
    testStorage["DOSE_CFG_SEEN"] = 7;
    machine.volumes.setup();
    require(machine.volumes.dose.ready() && pulseTarget(machine.volumes, Event::LEFT_SINGLE_ESPRESSO) == 62 &&
                testStorage.at("DOSE_CFG_SEEN") == 7,
            "loading a readable snapshot cannot silently repair a corrupt publication marker");
    testStorage["DOSE_CFG_SEEN"] = 1;

    // The NVS API may report a CRC-dropped blob as missing, not unreadable.
    testBlobs.erase("DOSE_CFG");
    testStorage.erase("DOSE_CFG");
    VolumetricsHelper cold{store};
    cold.setup();
    require(cold.dose.storageState() == DoseControl::StorageState::Unreadable && !testBlobs.count("DOSE_CFG"),
            "a snapshot lost after publication cannot start from defaults");
    testFailReadKey = "DOSE_CFG_SEEN";
    cold.setup();
    testFailReadKey.clear();
    require(cold.dose.storageState() == DoseControl::StorageState::Unavailable && !testBlobs.count("DOSE_CFG"),
            "a temporarily inaccessible marker is not permission to publish defaults or repair");
    testStorage["DOSE_CFG_SEEN"] = 7;
    cold.setup();
    require(cold.dose.storageState() == DoseControl::StorageState::Unreadable && !testBlobs.count("DOSE_CFG") &&
                testStorage.at("DOSE_CFG_SEEN") == 7, "an unsupported publication marker stays untouched");
}

void doseSnapshotValidation()
{
    StateMachineFixture m;
    testStorage["FM_P_L_S"] = 42;
    testStorage["DOSES"] = testStorage["DOSES_SEEN"] = testStorage["SCALE"] = 1;
    const auto keys = testStorage;
    m.volumes.setup();
    require(m.volumes.dose.ready() && m.volumes.dose.settings() == DoseSettings{} &&
                !testBlobs.count("DOSE_CFG") && testStorage == keys,
            "old storage keys are neither imported nor erased on an unprogrammed machine");

    require(m.preferences.writeDoseSettings({DoseMode::Volumetric, {63, 0, 0, 0}}) == PreferenceHelper::DoseWrite::Saved,
            "seed valid settings to construct an obsolete-width snapshot");
    auto obsolete = testBlobs.at("DOSE_CFG").substr(0, 152);
    obsolete[0] = 1;
    testBlobs["DOSE_CFG"] = obsolete;
    m.volumes.setup();
    require(!m.volumes.dose.ready() && m.volumes.dose.setName(Preset::LeftSingle, "Unsafe", false) == 2 && testBlobs.at("DOSE_CFG") == obsolete,
            "a v1 snapshot stays on flash until explicit full repair");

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
            require(m.volumes.dose.setTarget(Preset(0), DoseMode::BrewByWeight, 170, false) == 0, "seed a saved weight target");
        }
        else
            require(m.volumes.dose.setTarget(Preset(0), DoseMode::Volumetric, 17, false) == 0, "seed a saved pulse target");
        if (durable)
            testFailAckKey = "DOSE_CFG";
        else
            testFailWriteKey = "DOSE_CFG";
        require(m.volumes.dose.setMode(after, true, false) == 2 && m.volumes.dose.settings().mode == before,
                "an unconfirmed commit must not apply a new mode to RAM");
        testFailAckKey.clear();
        testFailWriteKey.clear();
        require(m.volumes.dose.ready() == !durable, "an unchanged readback stays usable, an ambiguous write blocks edits");
        m.tick(Event::LEFT_SINGLE_ESPRESSO);
        require(m.state.outputs().pump() == !durable, "preset runs only when the previous mode is confirmed");
        m.tick(Event::CONTINUOUS);
        require(m.state.outputs().pump() == durable, "manual water can start or stop in both storage states");
        if (durable)
        {
            require(m.volumes.dose.setTarget(Preset(1), DoseMode::BrewByWeight, 185, false) == 2, "never write a stale partial update");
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
    require(m.volumes.dose.setTarget(Preset(1), DoseMode::Volumetric, 57, false) == 0, "seed a durable pulse target");
    testFailOpen = true;
    m.volumes.setup();
    m.tick(Event::NONE, Event::NONE, false, 5000);
    testFailOpen = false;
    m.tick(Event::NONE, Event::NONE, false, 4999);
    require(!m.volumes.dose.ready(), "a failed open waits another five seconds before retrying");
    m.tick(Event::NONE, Event::NONE, false, 1);
    require(m.volumes.dose.ready() && m.volumes.dose.settings().targets == DoseValues{0, 57, 0, 0},
            "retry a boot open failure without rebooting");

    m.volumes.queueLearnedDose(Preset::LeftSingle, 219);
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
    invalid.names[3] = {'\n'};
    require(m.volumes.dose.repair(invalid, true, false) == DoseControl::Invalid && testBlobs.at("DOSE_CFG") == "truncated",
            "repair rejects a nonprintable name without replacing the corrupt snapshot");
    testFailOpen = true;
    require(m.volumes.dose.repair(replacement, true, false) == 2 && !m.volumes.dose.ready() &&
                m.volumes.dose.settings().targets == DoseValues{219, 57, 0, 0}, "failed repair preserves last readable settings");
    testFailOpen = false;
    require(m.volumes.dose.repair(replacement, true, false) == 0 && m.volumes.dose.ready() &&
                m.volumes.dose.settings() == replacement && !testBlobs.count("DOSE_CFG_SEEN"), "repair replaces the entire snapshot and marker");
    require(m.volumes.dose.repair({}, true, false) == 2, "repair cannot replace a healthy snapshot");
    VolumetricsHelper reboot{store};
    testStorage["DOSE_CFG_SEEN"] = 7;
    reboot.setup();
    require(reboot.dose.settings() == replacement && testStorage.at("DOSE_CFG_SEEN") == 7,
            "an ordinary load cannot replace an unsupported marker when the snapshot is readable");
    testStorage["DOSE_CFG_SEEN"] = 1;

    const auto writes = testBlobWrites;
    require(m.volumes.dose.setTarget(Preset(4), DoseMode::BrewByWeight, 183, false) == 3, "a nonexistent dose slot cannot be set");
    require(m.volumes.dose.setTarget(Preset::LeftDouble, DoseMode::BrewByWeight, 0, false) == DoseControl::Invalid &&
                m.volumes.dose.setTarget(Preset::LeftDouble, DoseMode::BrewByWeight, 1001, false) == DoseControl::Invalid &&
                m.volumes.dose.setTarget(Preset::LeftDouble, DoseMode::Timed, 183, false) == DoseControl::Invalid &&
                m.volumes.dose.setTargets(DoseMode::Timed, {0, 316, 0, 427}) == DoseControl::Invalid &&
                m.volumes.dose.setTarget(Preset::LeftDouble, DoseMode::BrewByWeight, 185, true) == DoseControl::Busy &&
                testBlobWrites == writes && m.volumes.dose.settings() == replacement,
            "zero, out-of-range, wrong-unit and busy edits preserve the saved target");
    require(m.volumes.dose.clearTarget(Preset::None, false) == DoseControl::Invalid &&
                m.volumes.dose.clearTarget(Preset::LeftDouble, true) == DoseControl::Busy,
            "clear rejects both a non-preset and an edit during a water operation");
    m.volumes.queueLearnedDose(Preset::LeftDouble, 185);
    require(m.volumes.dose.clearTarget(Preset::LeftDouble, false) == DoseControl::Busy,
            "a reserved internal write holds off external edits");
    m.save();
    require(testBlobWrites == writes && m.volumes.dose.settings() == replacement,
            "a learned pulse or time cannot be stored as a weight target");
    m.volumes.queueLearnedDose(Preset::None, 425);
    m.save();
    require(testBlobWrites == writes && m.volumes.dose.settings() == replacement && !m.state.programming.busy(),
            "a missing preset cannot overwrite a saved slot or keep the reservation");
    require(m.volumes.dose.setTarget(Preset(1), DoseMode::BrewByWeight, 183, false) == 0 && m.volumes.dose.setName(Preset::LeftSingle, "Short", false) == 0 &&
                testBlobWrites == writes, "unchanged targets and names skip flash");
    testFailAckKey = "DOSE_CFG";
    const auto edit = m.volumes.dose.setTargets(DoseMode::BrewByWeight, {211, 173, 99, 299});
    testFailAckKey.clear();
    require(edit == 2 && !m.volumes.dose.ready() && m.volumes.dose.settings() == replacement &&
                m.volumes.dose.setName(Preset::LeftDouble, "Stale", false) == 2, "ambiguous weight edit blocks all stale partial writes");
    m.tick(Event::NONE, Event::NONE, false, 5000);
    require(m.volumes.dose.ready() &&
                m.volumes.dose.settings().targets == DoseValues{211, 173, 99, 299} && m.volumes.dose.settings().names == replacement.names,
            "recovery reconciles the new weight snapshot");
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
            return m.volumes.activity(false).pulsesPerLitre[group - 1];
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
            require(m.volumes.editCleaning(4, {8000, 123, 17, 12}, false) == cleaning::Result::StorageError,
                    "cleaning edits wait for the storage read");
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

    for (const char *key : {"T_M", "FM_PPL_1", "FM_PPL_2"})
    {
        StateMachineFixture m;
        testStorage = {{"T_M", 3100}, {"FM_PPL_1", 4321}, {"FM_PPL_2", 1234}, {"CLEANING", 1}}; // Wrong cleaning type.
        testFailReadKey = key;
        m.volumes.setup();
        require(m.volumes.repairCleaning({8000, 123, 17, 12}, false) == cleaning::Result::Saved,
                "repair the corrupt cleaning record while another setting is inaccessible");
        m.tick(Event::NONE, Event::NONE, false, 5000); // Only the scalar retry fails.
        testFailReadKey.clear();
        m.tick(Event::NONE, Event::NONE, false, 5000);
        const auto calibration = m.volumes.activity(false).pulsesPerLitre;
        require(m.volumes.getTeaWaterSetting() == 3100 && calibration[0] == 4321 && calibration[1] == 1234 &&
                    m.volumes.cleaning().cycles == 17,
                "a cleaning repair cannot mask an outstanding Tea or calibration read");
    }

    for (const bool wrongType : {false, true})
    {
        StateMachineFixture m;
        diagnostics::journal.clear();
        testStorage["FM_PPL_1"] = 65536;
        if (wrongType)
            testBlobs["FM_PPL_1"] = "wrong type";
        m.volumes.setup();
        const auto &log = diagnostics::journal.entries();
        require(m.volumes.activity(false).pulsesPerLitre[0] == 0 &&
                    log.totals[unsigned(diagnostics::Code::SettingsUnreadable)].count == 1,
                "invalid calibration never wraps or masquerades as a valid value");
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
    require(machine.volumes.writeTeaWaterSetting(3000) && store.writeCleaning({10000, 5000, 6, 100}) &&
                store.setULong(PreferenceKey::PulsesPerLitreGroupOne, 321) && store.setULong(PreferenceKey::BootCount, 67),
            "seed independent settings");
    machine.volumes.setup();
    require(store.setULong(PreferenceKey::TeaWaterMilliseconds, 9000), "seed temporarily unavailable tea record");
    testStorage["DOSE_CFG"] = 17; // Wrong NVS type.
    testFailReadKey = "T_M";
    machine.volumes.setup();
    require(machine.volumes.getTeaWaterSetting() == 3000 && machine.volumes.cleaning().cycles == 6,
            "unreadable tea retains its active duration without affecting backflush");
    testFailReadKey = "CLEANING";
    machine.volumes.setup();
    require(machine.volumes.getTeaWaterSetting() == 9000 && machine.volumes.cleaning().cycles == 6,
            "inaccessible cleaning settings retain the active value while tea can recover");
    testFailReadKey = "FM_PPL_1";
    machine.volumes.setup();
    testFailReadKey.clear();
    require(machine.volumes.activity(false).pulsesPerLitre[0] == 321,
            "unavailable calibration retains its active value");
    testBlobs["FM_PPL_1"] = "wrong type";
    machine.volumes.setup();
    require(machine.volumes.activity(false).pulsesPerLitre[0] == 321 &&
                testBlobs.at("FM_PPL_1") == "wrong type",
            "corrupt calibration retains its active value and does not rewrite storage");
    unsigned settings = 0;
    const auto &log = journal.entries();
    for (unsigned i = 0; i < log.size; ++i)
        if (log.events[i].code == Code::SettingsUnreadable && log.events[i].severity == Severity::Error)
            settings |= 1u << log.events[i].context;
    require(settings == ((1u << unsigned(Setting::Doses)) | (1u << unsigned(Setting::Tea)) |
                         (1u << unsigned(Setting::Backflush)) | (1u << unsigned(Setting::CalibrationOne))),
            "corrupt settings report their own error context without recording unrelated settings");
    machine.tick(Event::LEFT_SINGLE_ESPRESSO);
    require(!machine.state.groupOne.open() && !pulseTarget(machine.volumes, Event::LEFT_SINGLE_ESPRESSO) &&
                !testBlobs.count("DOSE_CFG") && testStorage.at("DOSE_CFG") == 17,
            "a corrupt record stays on flash and does not enable automatic dosing");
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
    good.id = 0x100000009;
    testStorage["SHOT_EPOCH"] = 1;
    require(store.writeShot(9, shots::encodeStored(good)), "seed a history record");
    testFailReadKey = "BOOTS";
    ShotHistory history;
    history.load(store);
    testFailReadKey.clear();
    require(history.entries().records[9].seq == 9 && history.entries().boot == 68 && testStorage.at("BOOTS") == 67,
            "unreadable boot counter survives startup and readable history remains usable");

    PreferenceHelper::Read networkRead;
    testNetworkBytes.clear();
    for (bool namespaceExists : {false, true})
    {
        testNetworkNamespace = namespaceExists;
        require(!PreferenceHelper::readNetwork(&networkRead).length && networkRead == PreferenceHelper::Read::Missing,
                "both an absent network namespace and an absent config key are genuinely missing");
    }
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
