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

    testFailWriteKey = "DIAG";
    log.record(Code::ProbeRead);
    testMillis += 60000;
    log.persist(store, true);
    const unsigned failedAgain = testBlobWrites;
    testMillis += 5000;
    log.persist(store, true);
    require(testBlobWrites == failedAgain + 1 && data.totals[unsigned(Code::JournalWrite)].count == 2,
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
    require(log.activeContexts(Code::JournalUnreadable) == 0, "confirmed explicit clear repairs the journal");
    const auto good = testBlobs.at("DIAG");
    auto futureFormat = good;
    auto invalidSize = good;
    futureFormat[0] = 3;
    invalidSize[4] = 21;
    for (const auto &bad : {good.substr(1), futureFormat, invalidSize})
    {
        testBlobs["DIAG"] = bad;
        log.begin(store, ESP_RST_POWERON, "image");
        log.persist(store, true);
        require(log.entries().size == 1 && log.entries().events[0].code == Code::JournalUnreadable &&
                    testBlobs.at("DIAG") == bad,
                "wrong length, unsupported format and invalid ring cursor block automatic replacement");
    }

    // Historical v1 byte offsets, independent of the v2 C++ structure.
    std::string legacy(1672, '\0');
    legacy[0] = 1;
    legacy[4] = 2;
    legacy[8] = 7;
    legacy[12] = 'v';
    legacy[68] = 'v';
    legacy[64] = 17;  // First event's pulse measurement.
    legacy[108] = 11; // NoFlow.
    legacy[124] = 42; // Second event's legacy weight measurement.
    legacy[168] = 13; // ScaleAborted.
    legacy[1560] = 3; // NoFlow lifetime count.
    legacy[1616] = 5; // ScaleAborted lifetime count.
    testBlobs["DIAG"] = legacy;
    log.begin(store, ESP_RST_POWERON, "new-image");
    const auto &migrated = log.entries();
    require(migrated.size == 2 && migrated.boot == 8 && migrated.events[0].code == Code::NoFlow &&
                migrated.events[0].measurement == 17 && migrated.events[1].code == Code::ScaleAborted &&
                migrated.events[1].measurement == int32_t(ScaleAbort::Unknown) &&
                migrated.totals[11].count == 3 && migrated.totals[13].count == 5 && migrated.totals[17].count == 0,
            "v1 ring and totals load into fixed v2 slots without interpreting a legacy weight as a cause");
    log.persist(store, false);
    require(testBlobs.at("DIAG") == legacy, "migration is buffered until idle");
    log.persist(store, true);
    require(testBlobs.at("DIAG").size() == 1756 && testBlobs.at("DIAG")[0] == 2,
            "first idle write upgrades to the exact v2 layout");

    legacy[0] = 2;
    testBlobs["DIAG"] = legacy;
    log.begin(store, ESP_RST_POWERON, "image");
    log.persist(store, true);
    require(log.activeContexts(Code::JournalUnreadable) == 1 && testBlobs.at("DIAG") == legacy,
            "a current format header does not make a truncated blob safe to overwrite");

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
}
