#include "network/HomeAssistant.h"
#include "config/SelectedMachine.h"
#include <cassert>
#include <cstring>
#include <utility>
#include <cstdio>
#include <map>
#include <set>
#include <string_view>

static void checkCommand(std::string_view topic, std::string_view json, const std::string &base, const std::string &key,
                         unsigned &numbers, unsigned &selects)
{
    if (topic.find("homeassistant/number/") == 0)
    {
        ++numbers;
        const auto expected = key.find("scale_") == 0 ? R"("min":1,"max":100,"step":0.1)" :
                                                       R"("min":1,"max":4294967295,"step":1)";
        assert(json.find(expected) != std::string_view::npos);
        assert(json.find(base + "/" + key + "/set") != std::string_view::npos);
    }
    else if (topic.find("homeassistant/select/") == 0)
    {
        ++selects;
        assert(key == "scale_mode" && json.find(base + "/scale_mode/set") != std::string_view::npos);
        assert(json.find(R"("options":["Volumetric","Brew by weight"])") != std::string_view::npos);
        assert(json.find(R"("state_topic":")" + base + R"(/state")") != std::string_view::npos);
        assert(json.find(R"("value_template":"{{ value_json.scale_mode }}")") != std::string_view::npos);
        assert(json.find(R"("optimistic":true)") == std::string_view::npos);
    }
    else
        assert(json.find("command_topic") == std::string_view::npos);
}

static std::string testState()
{
    telemetry::Snapshot machine{0xf3, 2, {3, 0, 70000, UINT32_MAX}, {6, 10, 12, 34, true}, true};
    machine.boilerFillWarning = true;
    assert(telemetry::encode(machine, 0)[4] == 0xc2);
    scale::Activity activity{scale::Program::Idle,
                             {{{scale::Link::Ready, scale::Phase::Taring, -1},
                               {scale::Link::Ready, scale::Phase::Settling, 360}}}};
    auto mode = DoseMode::BrewByWeight;
    DoseValues targets{10, 360, 513, 1000};
    shots::Record shot{21, 0, 1, 50, 2, 3, 0, 1, 287, 140, 0, 360, -35, 4};
    const auto state = homeAssistant::state(machine, mode, targets, activity, shot, UINT32_MAX);
    assert(state.size() < 1400);
    for (auto expected : {R"("hot_water":"OFF")", R"("group1_taring":"ON")", R"("group2_dispensing":"ON")",
                          R"("boiler_fill_warning":"ON")", R"("group1_no_flow":"OFF")", R"("group2_no_flow":"ON")",
                          R"("group1_button":"Right double")", R"("group2_cycle":10)", R"("group1_pulses":70000)",
                          R"("group1_target":4294967295)", R"("programming":"Group 2")", R"("scale_weight":-0.1)",
                          R"("scale_left_double":36.0)", R"("scale_right_double":100.0)", R"("uptime":4294967280)",
                          R"("updating":"ON")", R"("dose_left_single":null)",
                          R"("group1_scale_phase":"Taring")", R"("group2_scale_phase":"Settling")", R"("group2_taring":"OFF")",
                          R"("shots":21)",
                          R"("last_shot_group":2)", R"("last_shot_button":"Right double")",
                          R"("last_shot_duration":28.7)", R"("last_shot_pulses":140)", R"("last_shot_weight":-3.5)"})
        assert((state.find(expected) != std::string::npos) == (GROUP_TWO_ACTIVE || std::string_view(expected).substr(0, 8) != "\"group2_"));
    puts(state.c_str());
    DoseNames names{};
    constexpr char custom[] = "Café \"Nord\"";
    memcpy(names[3].data(), custom, sizeof(custom));
    const auto named = homeAssistant::state(machine, mode, targets, activity, shot, UINT32_MAX, names, 1767225600);
    assert(named.find(R"("group1_button":"Café \"Nord\"")") != std::string::npos);
    assert(named.find(R"("last_shot_button":"Café \"Nord\"")") != std::string::npos);
    assert(named.find(R"("last_boot":"2026-01-01T00:00:00+00:00")") != std::string::npos);
    assert(state.find(R"("last_boot":null)") != std::string::npos);
    const auto leapDay = homeAssistant::state(machine, mode, targets, activity, shot, 0, names, 1709251199);
    assert(leapDay.find(R"("last_boot":"2024-02-29T23:59:59+00:00")") != std::string::npos);
    // Home Assistant rejects numbers below the announced minimum, so unset and inactive targets publish null.
    const auto pulses = homeAssistant::state(machine, DoseMode::Volumetric, {65537, 300, 0, 4660}, activity, shot, 0);
    for (auto expected : {R"("scale_mode":"Volumetric")", R"("dose_left_single":65537)",
                          R"("dose_left_double":300)", R"("dose_right_single":null)", R"("dose_right_double":4660)",
                          R"("scale_left_single":null)", R"("scale_right_double":null)"})
        assert(pulses.find(expected) != std::string::npos);
    assert(homeAssistant::state(machine, DoseMode::Timed, targets, activity, shot, 0).find(R"("scale_mode":"Timed")") != std::string::npos);
    assert(homeAssistant::state(machine, mode, {0, 360, 0, 0}, activity, shot, 0)
               .find(R"("scale_left_single":null,"scale_left_double":36.0)") != std::string::npos);
    activity.groups[0].link = scale::Link::Stale;
    shot = {20, 0, 1, 40, 1, 0, 0, 0, 255, 99, 99, 0, shots::unknownWeight, 0};
    const auto stale = homeAssistant::state(machine, mode, targets, activity, shot, 0);
    for (auto expected : {R"("scale_weight":null)", R"("shots":20)", R"("last_shot_weight":null)", R"("last_shot_duration":25.5)"})
        assert(stale.find(expected) != std::string::npos);
    activity.groups[0] = {scale::Link::Ready, scale::Phase::Taring, INT32_MIN};
    assert(homeAssistant::state(machine, mode, targets, activity, shot, 0).find(R"("scale_weight":null)") != std::string::npos);
    if constexpr (GROUP_TWO_ACTIVE)
    {
        activity.groups = {{{scale::Link::Stale, scale::Phase::Idle, INT32_MIN}, {scale::Link::Ready, scale::Phase::Idle, 271}}};
        assert(homeAssistant::state(machine, mode, targets, activity, shot, 0).find(R"("scale_weight":27.1)") != std::string::npos);
        activity.groups[0] = {scale::Link::Ready, scale::Phase::Idle, 92};
        assert(homeAssistant::state(machine, mode, targets, activity, shot, 0).find(R"("scale_weight":9.2)") != std::string::npos);
        activity.groups[1].phase = scale::Phase::Settling;
        assert(homeAssistant::state(machine, mode, targets, activity, shot, 0).find(R"("scale_weight":27.1)") != std::string::npos);
    }
    const auto empty = homeAssistant::state(machine, mode, targets, activity, {}, 0);
    for (auto expected : {R"("shots":0)", R"("last_shot_group":null)", R"("last_shot_button":null)",
                          R"("last_shot_duration":null)", R"("last_shot_pulses":null)", R"("last_shot_weight":null)"})
        assert(empty.find(expected) != std::string::npos);
    puts(stale.c_str());

    machine.programming = 255;
    machine.flags = 32;
    machine.one.cycle = 1;
    machine.two.button = 255;
    mode = DoseMode(255);
    activity.groups = {{{scale::Link(255), scale::Phase::Idle, 0}, {}}};
    shot.button = 255;
    const auto unknown = homeAssistant::state(machine, mode, targets, activity, shot, 0);
    for (const auto *expected : {R"("programming":"Unknown")", R"("scale_mode":"Unknown")",
                                 R"("scale_link":"Unknown")", R"("last_shot_button":"Unknown")",
                                 R"("group2_button":"Unknown")", R"("group2_enabled":"OFF")",
                                 R"("group1_taring":"OFF")", R"("group2_taring":"OFF")"})
        assert((unknown.find(expected) != std::string::npos) == (GROUP_TWO_ACTIVE || std::string_view(expected).substr(0, 8) != "\"group2_"));
    machine.one.cycle = 0;
    machine.one.button = 5; // Continuous held is not taring.
    assert(homeAssistant::state(machine, mode, targets, activity, shot, 0).find(R"("group1_taring":"OFF")") != std::string::npos);
    machine.one.button = 0;
    for (const auto flags : {0, 32 | 8})
    {
        machine.flags = flags;
        assert(homeAssistant::state(machine, mode, targets, activity, shot, 0).find(R"("group1_taring":"OFF")") != std::string::npos);
    }
    return state;
}

static std::string checkConfig(std::string_view topic, std::string_view json, const std::string &device,
                               const std::string &base, const std::string &state)
{
    const auto prefix = topic.find("/" + device + "/");
    assert(prefix != std::string::npos && topic.find("homeassistant/") == 0);
    const auto start = prefix + device.size() + 2;
    const std::string key(topic.substr(start, topic.find('/', start) - start));
    assert(topic.substr(start) == key + "/config");
    assert(json.size() < 1400 && json.find(device + "_" + key) != std::string_view::npos);
    assert(json.find(base + "/availability") != std::string_view::npos);
    assert(json.find(base + "/state") != std::string_view::npos);
    assert(json.find("{{ value_json." + key + " }}") != std::string_view::npos);
    assert(state.find("\"" + key + "\":") != std::string::npos);
    if (key == "boiler_fill_warning" || key == "group1_no_flow" || key == "group2_no_flow")
        assert(topic.find("homeassistant/binary_sensor/") == 0 && json.find(R"("device_class":"problem")") != std::string_view::npos);
    return key;
}

static void testDiscovery(const std::string &device, const std::string &state)
{
    const std::string base = "brewpilot/" + device;
    std::set<std::string, std::less<>> keys;
    std::set<std::string, std::less<>> cleared;
    unsigned numbers = 0;
    unsigned selects = 0;
    unsigned attempts = 0;
    const char *failTopic = nullptr;
    auto publish = [&attempts, &failTopic, &cleared, &device, &base, &state, &keys, &numbers, &selects](
                       std::string_view topic, const char *payload) {
        ++attempts;
        const std::string_view json(payload);
        if (failTopic && topic == failTopic)
            return false;
        if (json.empty())
        {
            // An empty retained config removes the sensor an older firmware announced under this key.
            assert(cleared.insert(std::string(topic)).second);
            return true;
        }
        if (json.find(base + "/state\"") == std::string_view::npos)
            return true;
        const auto key = checkConfig(topic, json, device, base, state);
        assert(keys.insert(key).second);
        checkCommand(topic, json, base, key, numbers, selects);
        puts(payload);
        return true;
    };
    assert(homeAssistant::discovery(device.c_str(), device.c_str(), publish));
    assert(keys.size() == (GROUP_TWO_ACTIVE ? 43 : 34) && numbers == 8 && selects == 0);
    assert(keys.count("group1_scale_phase") == 1 && keys.count("group2_scale_phase") == GROUP_TWO_ACTIVE);
    std::set<std::string, std::less<>> retired;
    for (auto key : {"scale_mode", "scale_left_single", "scale_left_double", "scale_right_single", "scale_right_double"})
        retired.insert("homeassistant/sensor/" + device + "/" + key + "/config");
    retired.insert("homeassistant/select/" + device + "/scale_mode/config");
    for (auto key : {"backflush_cycles", "tea_ms"})
        retired.insert("homeassistant/number/" + device + "/" + key + "/config");
    retired.insert("homeassistant/text/" + device + "/scale_assignment/config");
    for (auto key : {"group1_calibration", "group2_calibration", "calibration_status", "calibration_group",
                     "usage_group1_extractions", "usage_tea"})
        retired.insert("homeassistant/sensor/" + device + "/" + key + "/config");
    for (auto key : {"calibrate_group1", "calibrate_group2", "reset_usage_group1_extractions", "reset_usage_tea"})
        retired.insert("homeassistant/button/" + device + "/" + key + "/config");
    for (auto key : {"group1_extracting", "tea"})
        retired.insert("homeassistant/binary_sensor/" + device + "/" + key + "/config");
    assert(cleared == retired);
    for (const auto &[suffix, count] : {std::pair{"binary_sensor", 18u}, {"sensor", 3u}})
    {
        keys.clear();
        cleared.clear();
        attempts = 0;
        const auto topic = std::string("homeassistant/") + suffix + "/" + device +
                           (count == 18 ? "/filling/config" : "/scale_mode/config");
        failTopic = topic.c_str();
        assert(!homeAssistant::discovery(device.c_str(), device.c_str(), publish));
        assert(attempts == count);
    }
    failTopic = nullptr;
    attempts = 0;
    // The generic discovery API refuses an oversized document before publishing it.
    assert(!homeAssistant::discovery(std::string(1400, 'x').c_str(), device.c_str(), publish));
    assert(attempts == 17); // Only the tombstones precede the first nonempty config.
}

static void testDetails(const char *device)
{
    homeAssistant::Details snapshot{};
    snapshot.usage.machine[size_t(usage::Machine::PumpMs)] = UINT64_MAX;
    snapshot.usage.machine[size_t(usage::Machine::UptimeMs)] = 119999;
    snapshot.teaMs = 731;
    snapshot.usage.groups[0][size_t(usage::Group::Interrupted)] = 19;
    snapshot.settings.pauseMs = 0;
    snapshot.settings.cycles = 10;
    snapshot.cleaning.sinceCleaning[0] = 101;
    snapshot.cleaning.reminder[0] = true;
    snapshot.cleaning.concurrentBrewing = true;
    snapshot.health.wifiRssi = -72;
    snapshot.health.probe = {true, 0, 274};
    snapshot.health.storageStatsAvailable = true;
    snapshot.health.nvsFree = 24;
    snapshot.scale = scale::Identity{{1, 2, 3, 4, 5, 6}, 1, scale::Driver::Bookoo};
    snapshot.secondaryScale = scale::Identity{{9, 8, 7, 6, 5, 4}, 0, scale::Driver::Felicita};
    snapshot.activity.groups = {{{scale::Link::Ready, scale::Phase::Idle, -9}, {scale::Link::Stale, scale::Phase::Idle, 713}}};
    snapshot.doses.mode = DoseMode::Timed;
    snapshot.doses.targets[1] = 23456;
    constexpr char blend[] = "Café \"Nord\"\\\n";
    memcpy(snapshot.doses.names[1].data(), blend, sizeof(blend));
    using namespace diagnostics;
    snapshot.diagnostics.size = 2;
    snapshot.diagnostics.events[0] = {{9, 32, 0}, -31, "old", Code::ScaleAborted, 1, Source::Scale, Severity::Error};
    snapshot.diagnostics.events[1] = {{10, 1, 1800012345}, 7, "new", Code::NoFlow, 2, Source::Flow, Severity::Warning};
    snapshot.diagnostics.totals[unsigned(Code::ScaleAborted)] = {25, {3, 21, 0}, {9, 32, 0}};
    std::string state;
    homeAssistant::detailsState(snapshot, state);
    for (auto expected : {R"("usage_pump_ms":18446744073709551615)", R"("usage_group1_interrupted":19)", R"("usage_group1_shots":)", R"("usage_hot_water":)",
                          R"("usage_uptime_ms":60000)", R"("hot_water_ms":731)",
                          R"("group1_since_cleaning":101)", R"("group1_cleaning_due":"ON")", R"("cleaning_concurrent":"ON")",
                          R"("cleaning_cycles":10)", R"("cleaning_pause_ms":0)", R"("wifi_rssi":-72)", R"("nvs_free":24)",
                          R"("probe_raw":274)", R"("scale":"06:05:04:03:02:01/1/1")", R"("dose_mode":"Timed")",
                          R"("timed_left_single":null)", R"("timed_left_double":23456)", R"("name_left_single":"Left single")",
                          R"("name_left_double":"Café \"Nord\"\\\u000a")"})
        assert(state.find(expected) != std::string::npos);
    assert(state.find(R"("group1_scale_weight":-0.9)") != std::string::npos);
    assert(state.find(R"("group1_scale_link":"Connected")") != std::string::npos);
    if constexpr (groupCount == 2)
    {
        assert(state.find(R"("secondary_scale":"04:05:06:07:08:09/0/2")") != std::string::npos);
        assert(state.find(R"("group2_scale_link":"Signal lost")") != std::string::npos);
        assert(state.find(R"("group2_scale_weight":null)") != std::string::npos);
    }
    else
        assert(state.find("group2_scale_") == std::string::npos && state.find("\"secondary_scale\"") == std::string::npos);
    puts(state.c_str());
    std::string history;
    size_t largestPart = 0;
    const auto writeHistory = [&](const diagnostics::Log &log) {
        history.clear();
        homeAssistant::diagnosticState(log, [&](std::string_view part) {
            largestPart = std::max(largestPart, part.size());
            history += part;
        });
    };
    writeHistory(snapshot.diagnostics);
    for (auto expected : {R"("code":"ScaleAborted","severity":"error")", R"("measurement":-31)", R"("unix_s":null)",
                          R"("unix_s":1800012345)", R"("totals":{"ScaleAborted":{"count":25,"first":{"boot":3)"})
        assert(history.find(expected) != std::string::npos);
    puts(history.c_str());
    snapshot.diagnostics.events[0].code = Code(255);
    std::string empty;
    writeHistory(snapshot.diagnostics);
    assert(history.find(R"("code":"Unknown")") != std::string::npos);
    writeHistory({});
    assert(history == R"({"diagnostic_events":0,"diagnostic_history":{"events":[],"totals":{}}})");
    {
        diagnostics::Log full{};
        full.size = full.events.size();
        const diagnostics::Stamp latest{UINT32_MAX, UINT32_MAX, UINT32_MAX};
        for (auto &event : full.events)
        {
            event = {latest, INT32_MIN, {}, Code::ScaleHandoffTimeout, 255, Source::Scale, Severity::Warning};
            std::fill_n(event.firmware, sizeof(event.firmware), 'v');
        }
        for (unsigned i = 0; i < full.totals.size(); ++i)
            full.totals[i] = {UINT32_MAX, latest, latest};
        writeHistory(full);
        assert(history.size() > 4096 && largestPart <= 256); // Parts stay small however full the journal is.
        puts(history.c_str());
    }
    homeAssistant::detailsState({}, empty);
    snapshot.activity.groups[0].tenths = INT32_MIN;
    homeAssistant::detailsState(snapshot, state);
    assert(state.find(R"("group1_scale_weight":null)") != std::string::npos);
    snapshot.cleaningStorage = RecordState::Unavailable;
    homeAssistant::detailsState(snapshot, state);
    for (auto expected : {R"("cleaning_cycles":null)", R"("cleaning_pause_ms":null)",
                          R"("cleaning_settings_unreliable":"ON")"})
        assert(state.find(expected) != std::string::npos);
    assert(empty.find(R"("scale":"Unassigned")") != std::string::npos);
    assert(empty.find(R"("wifi_rssi":null)") != std::string::npos && empty.find(R"("probe_raw":null)") != std::string::npos);
    puts(empty.c_str());

    using Configs = std::map<std::string, std::string>;
    const auto discover = [&](const char *name) {
        Configs result;
        assert(homeAssistant::discovery(device, name, [&](const char *topic, const char *json) {
            assert(result.emplace(topic, json).second);
            return true;
        }, "example-ticket", 4294967295));
        return result;
    };
    const auto original = discover("Before");
    const auto renamed = discover("Café \"Nord\"\\");
    const auto base = std::string("homeassistant/button/") + device;
    assert(renamed.count(std::string("homeassistant/text/") + device + "/secondary_scale/config") == (groupCount == 2));
    assert(renamed.count(std::string("homeassistant/sensor/") + device + "/group2_scale_weight/config") == (groupCount == 2));
    assert(renamed.at(base + "/confirm_mode_timed/config").find(R"("payload_press":"example-ticket:4294967295")") != std::string::npos);
    assert(renamed.at(base + "/reset_usage/config").find(R"("payload_press":"example-ticket:PRESS")") != std::string::npos);
    for (auto [key, range] : {std::pair{"cleaning_pump_ms", R"("min":1,"max":20000,)"},
                              {"cleaning_pause_ms", R"("min":0,"max":20000,)"}, {"cleaning_cycles", R"("min":1,"max":10,)"}})
        assert(renamed.at(std::string("homeassistant/number/") + device + "/" + key + "/config").find(range) != std::string::npos);
    assert(original.size() == renamed.size());
    size_t resets = 0;
    for (const auto &[topic, config] : renamed)
    {
        // Every retained discovery publish must propagate a failure, including tombstones.
        const auto &failedTopic = topic;
        assert(!homeAssistant::discovery(device, "Before", [&](const char *name, const char *) { return failedTopic != name; }));
        const auto &old = original.at(topic);
        if (config.empty())
        {
            assert(old.empty());
            continue;
        }
        auto expected = old;
        const auto rename = expected.find(R"("name":"Before")");
        assert(rename != std::string::npos);
        expected.replace(rename, strlen(R"("name":"Before")"), R"("name":"Café \"Nord\"\\")");
        assert(expected == config); // Topics, device identifiers, unique IDs and command topics remain byte-for-byte.
        puts(config.c_str());
        if (topic.find("/reset_usage") != std::string::npos || topic.find("/reset_group") != std::string::npos ||
            topic.find("/clear_diagnostics/") != std::string::npos)
        {
            ++resets;
            assert(topic.find("homeassistant/button/") == 0 && config.find(R"("enabled_by_default":false)") != std::string::npos);
            assert(config.find(R"("retain":false)") != std::string::npos && config.find("state_topic") == std::string::npos);
        }
        if (config.find("value_template") != std::string::npos && config.find("/maintenance") != std::string::npos)
        {
            const auto end = topic.rfind('/');
            const auto key = topic.substr(topic.rfind('/', end - 1) + 1, end - topic.rfind('/', end - 1) - 1);
            assert(state.find("\"" + key + "\":") != std::string::npos);
        }
    }
    assert(resets == 7 + 12 * groupCount);
}

int main()
{
    const uint8_t mac[] = {0, 1, 2, 3, 0xab, 0xff};
    const auto device = telemetry::deviceName(mac);
    testDiscovery(device.data(), testState());
    testDetails(device.data());
    using Kind = network::Command::Kind;
    auto parse = [](const char *key, const char *value) { return homeAssistant::command(key, value, strlen(value)); };
    auto is = [](network::Command c, Kind kind, uint8_t index, uint32_t value) {
        return c.kind == kind && c.index == index && c.value == value;
    };
    assert(parse("backflush", "1").kind == Kind::None);
    assert(parse("scale_mode", "Brew by weight").kind == Kind::None);
    assert(is(parse("hot_water_ms", "731"), Kind::TeaTime, 0, 731) && parse("hot_water_ms", "0").kind == Kind::None);
    assert(is(parse("cancel_arm", "PRESS"), Kind::CancelArm, 0, 0));
    assert(is(parse("clear_target_right_single", "1234"), Kind::ClearTarget, 2, 1234));
    assert(parse("clear_target_right_single", "PRESS").kind == Kind::None);
    assert(parse("confirm_mode_timed", "PRESS").kind == Kind::None);
    assert(homeAssistant::bootTime(8000000, 7500000) == 0);
    assert(homeAssistant::bootTime(1767225607499999LL, 7500000) == 1767225600);
    assert(is(parse("scale_right_single", "36.5"), Kind::Target, 2, 365) && is(parse("scale_left_single", "1"), Kind::Target, 0, 10));
    assert(is(parse("scale_left_double", "100.0"), Kind::Target, 1, 1000) && is(parse("scale_right_double", "18.2"), Kind::Target, 3, 182));
    assert(is(parse("dose_right_double", "4294967295"), Kind::Dose, 3, UINT32_MAX) && is(parse("dose_left_double", "10000"), Kind::Dose, 1, 10000));
    for (auto [key, value] : {std::pair{"cleaning_cycles", "0"}, {"cleaning_cycles", "01"}, {"cleaning_cycles", "1.0"},
                              {"cleaning_cycles", ""}, {"scale_mode", "volumetric"}, {"scale_left_single", "0.9"},
                              {"scale_left_single", "100.1"}, {"scale_left_single", "36.55"}, {"scale_left_single", "36.50"},
                              {"scale_left_single", "36."}, {"scale_left_single", "36x5"},
                              {".5", ".5"}, {"scale_left_single", ".5"}, {"scale_left_single", "-1"}, {"dose_left_single", "0"},
                              {"scale_left_single", "36./"}, {"scale_left_single", "36.:"}, {"dose_left_single", "10000000000"},
                              {"dose_left_single", "4294967296"}, {"dose_left_single", "12.0"}, {"dose_left_single", "3x"},
                              {"group1_pulses", "3"}, {"dose_middle", "3"}})
        assert(parse(key, value).kind == Kind::None);

    assert(is(parse("cleaning_pause_ms", "0"), Kind::Cleaning, 1, 0));
    assert(is(parse("cleaning_pause_ms", "20000"), Kind::Cleaning, 1, 20000));
    assert(is(parse("cleaning_pump_ms", "20000"), Kind::Cleaning, 0, 20000));
    assert(is(parse("cleaning_cycles", "10"), Kind::Cleaning, 2, 10));
    assert(is(parse("cleaning_reminder_every", "0"), Kind::Cleaning, 3, 0));
    assert(is(parse("program_weight", "38.7"), Kind::ProgramWeight, 0, 387));
    assert(is(parse("timed_right_single", "27777"), Kind::TimedDose, 2, 27777));
    assert(is(parse("reset_usage", "PRESS"), Kind::ResetAll, 0, 0));
    assert(is(parse("reset_usage_fills", "PRESS"), Kind::ResetMachineCounter, uint8_t(usage::Machine::Fills), 0));
    assert(is(parse("reset_usage_group1", "PRESS"), Kind::ResetGroup, 1, 0));
    assert(is(parse("reset_usage_group1_interrupted", "PRESS"), Kind::ResetGroupCounter, 1, unsigned(usage::Group::Interrupted)));
    assert(is(parse("reset_group1_cleaning", "PRESS"), Kind::ResetCleaning, 1, 0));
    assert(is(parse("clear_diagnostics", "PRESS"), Kind::ClearDiagnostics, 0, 0));
    assert(parse("machine_name", "bad\nname").kind == Kind::None);
    const auto assignment = parse("scale", "F6:05:04:03:02:01/3/2");
    assert(is(assignment, Kind::AssignScale, 0, 1) && uint8_t(assignment.text[5]) == 0xf6 && assignment.text[0] == 1 &&
           assignment.text[6] == 3 && assignment.text[7] == 2);
    const auto secondary = parse("secondary_scale", "F6:05:04:03:02:01/3/2");
    if constexpr (groupCount == 2)
    {
        assert(is(secondary, Kind::AssignScale, 1, 1) && secondary.text == assignment.text);
        assert(is(parse("secondary_scale", ""), Kind::AssignScale, 1, 0));
    }
    else
        assert(secondary.kind == Kind::None && parse("secondary_scale", "").kind == Kind::None);
    for (const auto *bad : {"01/0/0", "06:05:04:03:02:01-1/0", "06:05:04:03:02:01/1-0", "06:05:04:03:02:01/4/0",
                            "06:05:04:03:02:01/1/3", "00:00:00:00:00:00/1/0", "06:05:04:03:02-01/1/0", "06:0Z:04:03:02:01/1/0"})
        assert(parse("scale", bad).kind == Kind::None);
    for (const auto *key : {"hot_water", "start", "stop", "pump", "group1_backflush", "reset_usage_group10"})
        assert(parse(key, "PRESS").kind == Kind::None);
    for (const auto &[key, value] : {std::pair{"cleaning_pump_ms", "0"}, {"cleaning_pump_ms", "20001"},
                                     {"cleaning_pause_ms", "20001"}, {"cleaning_cycles", "11"},
                                     {"program_weight", "100.1"}, {"reset_usage", "press"}, {"timed_right_single", "0"}})
        assert(parse(key, value).kind == Kind::None);
    for (const auto &name : {std::string(""), std::string(32, 'x'),
                            std::string("Café 早 ☕ 😀\xf4\x8f\xbf\xbf\xe0\xa0\x80\xed\x9f\xbf")})
    {
        const auto rename = parse("name_left_double", name.c_str());
        assert(rename.kind == Kind::DoseName && rename.index == 1 && std::string_view(rename.text.data(), name.size()) == name);
    }
    for (const auto &bad : {std::string(33, 'x'), std::string("a\0b", 3), std::string("a\nb"), std::string("\x7f"),
                           std::string("\x80"), std::string("\xf5"),
                           std::string("\xed\xa0\x80"), std::string("\xe0\x9f\x80"), std::string("\xf0\x8f\x80\x80"),
                           std::string("\xf4\x90\x80\x80"), std::string("\xc3x"), std::string("\xc3")})
        assert(homeAssistant::command("name_left_double", bad.data(), bad.size()).kind == Kind::None);

    const std::string prefix = "brewpilot/BrewPilot-1234/";
    assert(homeAssistant::topicKey(prefix + "dose_left_single/set", prefix) == "dose_left_single");
    for (const auto &topic : {prefix + "dose_left_single", prefix + "dose_left_single/state", prefix + "/set",
                              prefix + "set", prefix, std::string("brewpilot/Other-1234/backflush/set"),
                              std::string("homeassistant/BrewPilot-1234/backflush/set")})
        assert(homeAssistant::topicKey(topic, prefix).empty());
}
