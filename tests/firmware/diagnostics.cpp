#include "StateMachineFixture.h"
#include "storage/Diagnostics.h"
#include <esp_sntp.h>
#include <esp_system.h>
#include <string_view>

using namespace diagnostics;

void diagnosticJournal()
{
    StateMachineFixture machine;
    auto &store = machine.preferences;
    Journal log;
    watchClock();
    log.begin(store, ESP_RST_POWERON, "first-image");
    require(log.entries().size == 0 && log.entries().boot == 1, "power-on is not an occurrence");
    for (int occurrence = 1; occurrence <= 21; ++occurrence)
    {
        testMillis = occurrence * 1000;
        log.condition(Code::NoFlow, 1, true, occurrence);
        log.condition(Code::NoFlow, 1, true, -1);
        log.condition(Code::NoFlow, 1, false);
    }
    const auto &data = log.entries();
    const auto &flow = data.totals[unsigned(Code::NoFlow)];
    require(data.size == 20 && data.events[0].measurement == 2 && data.events[19].measurement == 21 &&
                flow.count == 21 && flow.first.uptimeSeconds == 1 && flow.last.uptimeSeconds == 21,
            "the 21st edge drops only the oldest occurrence and retains complete lifetime totals");
    const auto &last = data.events[19];
    require(last.context == 1 && last.at.boot == 1 && last.at.unixSeconds == 0 && last.source == Source::Flow &&
                last.severity == Severity::Warning && std::string_view(last.firmware) == "first-image",
            "events identify the condition and build without inventing a timestamp");
    log.persist(store, false);
    require(!testBlobs.count("DIAG"), "no flash write while busy");
    log.persist(store, true);
    const auto stored = testBlobs.at("DIAG");
    require(stored.size() == 1756, "journal fits in 57 NVS entries before page splits");
    const unsigned writes = testBlobWrites;
    log.persist(store, true);
    require(testBlobWrites == writes, "an unchanged journal does not rewrite flash");

    for (auto reset : {ESP_RST_SW, ESP_RST_PANIC, ESP_RST_INT_WDT, ESP_RST_TASK_WDT, ESP_RST_WDT, ESP_RST_BROWNOUT,
                       ESP_RST_PWR_GLITCH, ESP_RST_CPU_LOCKUP})
    {
        log.begin(store, reset, "next-image");
        require(data.boot == 2 && data.size == 20 && data.totals[unsigned(Code::NoFlow)].count == 21,
                "boot restores the journal and its totals together");
        const auto &event = data.events[19];
        if (reset == ESP_RST_SW)
            require(event.code == Code::NoFlow, "planned restart is not an error");
        else
            require(event.code == Code::AbnormalReset && event.measurement == reset && event.at.boot == 2 &&
                        event.at.unixSeconds == 0 && std::string_view(event.firmware) == "first-image",
                    "abnormal reset preserves the reason and attributes it to the previous image");
    }

    testClockSync(nullptr);
    log.condition(Code::BoilerFill, 0, true);
    require(data.events[19].at.unixSeconds >= 1700000001u && std::string_view(data.events[19].firmware) == "next-image",
            "an event after the SNTP notification uses current UTC and this boot's build");
    log.clear();
    log.condition(Code::BoilerFill, 0, true);
    require(data.size == 0 && !data.totals[unsigned(Code::BoilerFill)].count && log.activeContexts(Code::BoilerFill) == 1,
            "clear removes history and totals without clearing or re-recording an active warning");
    log.condition(Code::BoilerFill, 0, false);
    log.condition(Code::BoilerFill, 0, true);
    log.record(Code::NoFlow, 1, 0, time_t(UINT32_MAX) + 1);
    require(data.size == 2 && data.totals[unsigned(Code::BoilerFill)].count == 1 && !data.events[1].at.unixSeconds,
            "a recurrence records again and an out-of-range wall clock cannot truncate into a bogus date");

    testFailWriteKey = "DIAG";
    log.persist(store, true);
    require(data.totals[unsigned(Code::JournalWrite)].count == 1 && testBlobs.at("DIAG") == stored,
            "failed save leaves the previous durable journal intact and records the failure in RAM");
    unsigned attempts = writes + 1;
    for (uint32_t delayMs : {5000u, 10000u, 20000u, 40000u, 80000u, 160000u, 300000u, 300000u})
    {
        testMillis += delayMs - 1;
        log.persist(store, true);
        require(testBlobWrites == attempts, "failed writes back off up to five minutes even if idle");
        ++testMillis;
        log.persist(store, true);
        ++attempts;
        require(data.totals[unsigned(Code::JournalWrite)].count == 1 && testBlobWrites == attempts,
                "failed retries do not create more occurrences");
    }
    testFailWriteKey.clear();
    testMillis += 300000;
    log.persist(store, true);
    Journal reboot;
    reboot.begin(store, ESP_RST_POWERON, "next-image");
    require(reboot.entries().size == 3 && reboot.entries().totals[unsigned(Code::JournalWrite)].count == 1 &&
                reboot.entries().totals[unsigned(Code::AbnormalReset)].count == 0 &&
                reboot.entries().totals[unsigned(Code::BoilerFill)].count == 1,
            "retry persists the new complete journal, including the error and cleared counts");

    const unsigned afterRecovery = testBlobWrites;
    for (unsigned i = 1; i <= 90; ++i)
    {
        testMillis += 2000;
        log.condition(Code::ProbeRead, 0, true, -3);
        log.condition(Code::ProbeRead, 0, false);
        log.persist(store, true);
    }
    require(testBlobWrites == afterRecovery + 3 && data.totals[unsigned(Code::ProbeRead)].count == 90,
            "a probe flapping every two seconds counts every episode but commits only once per minute");

    const auto beforeClear = testBlobWrites;
    log.clear(); // Immediately after the last batched write.
    log.persist(store, false);
    require(testBlobWrites == beforeClear, "explicit clear still waits until water is off");
    log.persist(store, true);
    reboot.begin(store, ESP_RST_POWERON, "next-image");
    require(testBlobWrites == beforeClear + 1 && !reboot.entries().size && !reboot.entries().totals[unsigned(Code::ProbeRead)].count,
            "the first safe pass durably clears diagnostics before the minute deadline");

    log.record(Code::FirmwareInstall, 0, 4);
    log.persist(store, true);
    require(testBlobWrites == beforeClear + 1, "a new event waits for the next batch");
    log.writeSoon();
    log.persist(store, true);
    require(testBlobWrites == beforeClear + 2, "writeSoon skips the batching once");

    testFailWriteKey = "DIAG";
    log.record(Code::ProbeRead);
    testMillis += 60000;
    log.persist(store, true);
    const unsigned failedAgain = testBlobWrites;
    testMillis += 5000;
    log.persist(store, true);
    require(testBlobWrites == failedAgain + 1 && data.totals[unsigned(Code::JournalWrite)].count == 1,
            "a new failure after recovery starts again at the five-second retry delay");
    testFailWriteKey.clear();
    watchClock();
}

void diagnosticJournalRecovery()
{
    StateMachineFixture machine;
    auto &store = machine.preferences;
    Journal log;
    log.begin(store, ESP_RST_PANIC, "image");
    require(log.entries().size == 1 && !log.entries().events[0].firmware[0], "first crash has no previous build");
    testFailOpen = true;
    log.persist(store, true);
    require(log.activeContexts(Code::JournalWrite) == 1, "failure to open flash is also a write failure");
    log.begin(store, ESP_RST_POWERON, "image");
    require(log.activeContexts(Code::JournalUnreadable) == 1 && !log.entries().boot,
            "a failed read cannot assume a fresh installation or known boot count");
    testFailOpen = false;
    log.clear();
    log.persist(store, true);
    require(log.activeContexts(Code::JournalUnreadable) == 0, "an explicit clear replaces a journal that could not be read");
    const auto good = testBlobs.at("DIAG");
    auto futureFormat = good;
    auto invalidSize = good;
    futureFormat[0] = 3;
    invalidSize[4] = 21;
    std::string legacy(1672, '\0');
    legacy[0] = 1;
    for (const auto &bad : {good.substr(1), good + 'x', futureFormat, invalidSize, legacy})
    {
        testStorage["DIAG"] = bad.size();
        testBlobs["DIAG"] = bad;
        log.begin(store, ESP_RST_POWERON, "image");
        const auto &fresh = log.entries();
        require(!testBlobs.count("DIAG") && fresh.size == 1 && fresh.events[0].code == Code::JournalUnreadable &&
                    fresh.events[0].measurement == dropped && fresh.events[0].at.boot == 1 && fresh.boot == 1 &&
                    !log.activeContexts(Code::JournalUnreadable),
                "wrong length, unsupported format and invalid ring cursor start a journal that only says so");
        log.persist(store, true);
        require(testBlobs.at("DIAG").size() == good.size() && testBlobs.at("DIAG")[0] == good[0], "which saves again");
        Journal reboot;
        reboot.begin(store, ESP_RST_POWERON, "image");
        require(reboot.entries().size == 1 && reboot.entries().events[0].measurement == dropped,
                "the entry survives a reboot and is not repeated");
    }

    testBlobs.erase("DIAG");
    for (const auto error : {ESP_ERR_NVS_NOT_FOUND, ESP_ERR_NVS_TYPE_MISMATCH})
    {
        testStorage["DIAG"] = 17;
        testBlobs.erase("DIAG");
        if (error == ESP_ERR_NVS_TYPE_MISMATCH)
        {
            testFailReadKey = "DIAG";
            testBlobReadError = error;
        }
        log.begin(store, ESP_RST_POWERON, "image");
        require(!log.activeContexts(Code::JournalUnreadable) && !testStorage.count("DIAG"),
                "a key holding a different NVS type is deleted");
    }
    testFailReadKey.clear();
    testBlobReadError = -1;

    testStorage["DIAG"] = good.size();
    testBlobs["DIAG"] = good;
    log.begin(store, ESP_RST_POWERON, "image");
    log.record(Code::SettingsUnreadable, uint8_t(Setting::Doses));
    for (const auto cut : {PowerCut::BeforeCommit, PowerCut::AfterCommit})
    {
        testPowerCut = cut;
        testPowerCutKey = "DIAG";
        testMillis += 5000;
        try { log.persist(store, true); }
        catch (PowerCut reached) { require(cut == reached, "simulated cut reaches the requested commit boundary"); }
        require(testPowerCut == PowerCut::None, "the write reached the configured power cut");
        store.close(); // Simulate loss of the open handle with only NVS surviving.
        Journal reboot;
        reboot.begin(store, ESP_RST_POWERON, "image");
        const unsigned expected = cut == PowerCut::AfterCommit ? 1 : 0;
        require(reboot.entries().size == expected &&
                    reboot.entries().totals[unsigned(Code::SettingsUnreadable)].count == expected,
                "interrupted write leaves old or new ring and totals together");
    }
    testPowerCutKey.clear();

    for (const int pending : {3, 23})
    {
        testBlobs["DIAG"] = good;
        log.begin(store, ESP_RST_POWERON, "previous-image");
        for (int i = 1; i <= 23; ++i)
        {
            testMillis = 1000 * i;
            log.record(Code::NoFlow, 1, i, 1700000010 + i);
        }
        log.persist(store, true);
        const auto saved = testBlobs.at("DIAG");

        testMillis = 1000;
        testFailReadKey = "DIAG";
        // A typed miss with inaccessible key metadata cannot be treated as a fresh install.
        testBlobReadError = pending == 3 ? ESP_ERR_NVS_NOT_FOUND : -1;
        log.begin(store, ESP_RST_BROWNOUT, "next-image");
        const auto &data = log.entries();
        const auto &flow = data.totals[unsigned(Code::NoFlow)];
        const auto &reset = data.totals[unsigned(Code::AbnormalReset)];
        const auto &readFault = data.totals[unsigned(Code::JournalUnreadable)];
        require(data.boot == 0 && reset.count == 1 && readFault.count == 1 && !data.events[0].firmware[0],
                "an unavailable journal starts with an unknown boot and previous image");
        testMillis = 6000;
        log.persist(store, true); // First retry still cannot read the key.
        require(testBlobs.at("DIAG") == saved && readFault.count == 1 && reset.count == 1 && !data.boot,
                "another failed read does not write, advance the boot or repeat either event");
        testFailReadKey.clear();
        testBlobReadError = -1;
        for (int i = 1; i <= pending; ++i)
        {
            testMillis = 6000 + 250 * i;
            log.record(Code::NoFlow, 2, 100 + i, 1700000100 + i);
        }
        testMillis = 15999;
        log.persist(store, true);
        ++testMillis;
        log.persist(store, false);
        require(!data.boot && testBlobs.at("DIAG") == saved && flow.count == unsigned(pending),
                "backoff and a busy pass both defer reading, not just writing");

        testFailWriteKey = "DIAG";
        log.persist(store, true);
        require(data.boot == 2 && data.size == 20 && reset.count == 1 && reset.first.boot == 2 &&
                    reset.first.uptimeSeconds == 1 && readFault.count == 1 && readFault.last.boot == 2 &&
                    !log.activeContexts(Code::JournalUnreadable) && testBlobs.at("DIAG") == saved,
                "recover the prior boot once even when the first replacement write fails");
        require(flow.count == unsigned(23 + pending) && flow.first.boot == 1 && flow.first.uptimeSeconds == 1 &&
                    flow.first.unixSeconds == 1700000011 && flow.last.boot == 2 &&
                    flow.last.uptimeSeconds == (6000u + 250 * pending) / 1000 &&
                    flow.last.unixSeconds == unsigned(1700000100 + pending),
                "merge full aggregates and rebase only this boot's timestamps, even after event eviction");
        if (pending == 3)
        {
            require(data.events[0].measurement == 10 && data.events[0].at.boot == 1 &&
                        data.events[13].measurement == 23 && data.events[14].code == Code::AbnormalReset &&
                        data.events[14].at.boot == 2 && data.events[14].measurement == ESP_RST_BROWNOUT &&
                        std::string_view(data.events[14].firmware) == "previous-image" &&
                        data.events[15].code == Code::JournalUnreadable && data.events[16].measurement == 101,
                    "keep the newest stored suffix before provisional events and attribute the reset to the previous image");
        }
        else
            require(data.events[0].measurement == 105 && data.events[0].at.boot == 2,
                    "a full provisional window keeps no older events and drops only its own oldest entries");
        require(data.events[18].measurement == 100 + pending && data.events[18].context == 2 &&
                    std::string_view(data.events[18].firmware) == "next-image" && data.events[19].code == Code::JournalWrite,
                "newest events retain their own image and a failed write records a separate fault");

        testFailWriteKey.clear();
        testMillis += 5000;
        log.persist(store, true);
        Journal reboot;
        reboot.begin(store, ESP_RST_POWERON, "reboot");
        require(reboot.entries().boot == 3 && reboot.entries().totals[unsigned(Code::NoFlow)].count == unsigned(23 + pending) &&
                    reboot.entries().totals[unsigned(Code::AbnormalReset)].count == 1 &&
                    reboot.entries().totals[unsigned(Code::JournalUnreadable)].count == 1,
                "write retry persists the merged record without rereading it or recounting the reset");
    }

    testFailOpen = true;
    log.begin(store, ESP_RST_POWERON, "image");
    testFailOpen = false;
    testBlobs["DIAG"] = futureFormat;
    testMillis += 5000;
    log.persist(store, true);
    require(testBlobs.at("DIAG")[0] == 2 && !log.activeContexts(Code::JournalUnreadable) && log.entries().size == 2 &&
                log.entries().events[1].code == Code::JournalUnreadable && log.entries().events[1].measurement == dropped,
            "an unsupported snapshot discovered during retry is replaced with this boot's events");

    testBlobs["DIAG"] = futureFormat;
    testFailWriteKey = "DIAG";
    log.begin(store, ESP_RST_POWERON, "image");
    testFailWriteKey.clear();
    require(testBlobs.at("DIAG") == futureFormat && log.activeContexts(Code::JournalUnreadable) == 1 &&
                log.entries().size == 1 && !log.entries().events[0].measurement,
            "a journal that cannot be deleted is a fault, not a drop");
    testFailOpen = true;
    require(store.dropDiagnostics() == PreferenceHelper::Read::Unavailable, "deleting the journal needs an open store");
    testFailOpen = false;
}

void droppedDataIsRecorded()
{
    StateMachineFixture machine;
    auto &store = machine.preferences;
    const auto &log = journal.entries();
    const auto spoil = [](const std::string &key) {
        testStorage[key] = 3;
        testBlobs[key] = "bad";
    };
    const auto expectOnly = [&](Code code, uint8_t context, int32_t measurement, const char *message) {
        const auto &event = log.events[0];
        require(log.size == 1 && event.code == code && event.context == context && event.measurement == measurement &&
                    event.severity == Severity::Error && !journal.activeContexts(code), message);
    };
    const auto settingsEntry = [&](Setting setting) {
        expectOnly(Code::SettingsUnreadable, uint8_t(setting), dropped, "a dropped setting leaves one entry and no active fault");
    };
    const auto start = [&] {
        MachineSettings settings(store);
        settings.setup();
        ShotHistory().load(store);
        usage::Counters().load(store);
    };
    journal.begin(store, ESP_RST_POWERON, "image");
    start();
    require(!log.size, "a new machine has nothing to report");
    constexpr std::pair<const char *, Setting> records[]{
        {"DOSE_CFG", Setting::Doses}, {"SCALE_ID", Setting::Scale}, {"T_M", Setting::Tea},
        {"CLEANING", Setting::Backflush}, {"USAGE", Setting::Usage},
    };
    for (const auto &[key, setting] : records)
    {
        journal.clear();
        spoil(key);
        start();
        settingsEntry(setting);
        start();
        settingsEntry(setting);
    }

    journal.clear();
    std::string name;
    spoil("MACHINE_NAME");
    PreferenceHelper::readMachineName(name);
    settingsEntry(Setting::MachineName);
    journal.clear();
    testNetworkBytes = "bad";
    PreferenceHelper::dropNetwork();
    settingsEntry(Setting::Network);

    journal.clear();
    testStorage["SHOT_EPOCH"] = 0;
    start();
    settingsEntry(Setting::ShotIdentity);
    journal.clear();
    spoil("SHOT_NAMESPACE");
    start();
    settingsEntry(Setting::ShotNamespace);

    // A new shot format spoils every slot at once. The older entries must not be pushed out by that.
    journal.clear();
    for (unsigned slot = 0; slot < shots::capacity; ++slot)
        spoil(std::string("SHOT") + char('0' + slot / 10) + char('0' + slot % 10));
    start();
    expectOnly(Code::HistoryUnreadable, droppedShots, (1 << shots::capacity) - 1, "all dropped shots share one entry");

    // The startup libraries erase the partition before the journal is read.
    testStorage.clear();
    testBlobs.clear();
    PreferenceHelper::storageErased = true;
    journal.begin(store, ESP_RST_POWERON, "image");
    PreferenceHelper::storageErased = false;
    start();
    settingsEntry(Setting::All);
    journal.persist(store, true);
    journal.begin(store, ESP_RST_POWERON, "image");
    settingsEntry(Setting::All);
    require(std::string_view(log.events[0].firmware) == "image", "the entry names the firmware that found it");
}
