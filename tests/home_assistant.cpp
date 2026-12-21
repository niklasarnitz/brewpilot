#include "network/HomeAssistant.h"
#include <cassert>
#include <cstring>
#include <utility>
#include <cstdio>
#include <set>
#include <string_view>

constexpr uint8_t bothGroups = homeAssistant::groupOne | homeAssistant::groupTwo;

static void checkCommand(std::string_view topic, std::string_view json, const std::string &base, const std::string &key,
                         unsigned &numbers, unsigned &selects)
{
    if (topic.find("homeassistant/number/") == 0)
    {
        ++numbers;
        const auto expected = key == "backflush_cycles" ? R"("min":1,"max":10,"step":1)" :
                              key.find("scale_") == 0  ? R"("min":1,"max":100,"step":0.1)" :
                                                         R"("min":1,"max":4294967295,"step":1)";
        assert(json.find(expected) != std::string_view::npos);
        assert(json.find(base + "/" + (key == "backflush_cycles" ? std::string("backflush") : key) + "/set") != std::string_view::npos);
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
    scale::Status status{1, 9, 2, 1, 3, 1, 10, 0, 104, 1, 1, 2, 232, 3, 255, 255, 255, 255};
    // Extended doses with group 2 calibrated at 0xABCD pulses per litre.
    const doses::Status doseStatus{2, 4, 0, 0, 0, 1, 0, 44, 1, 15, 39, 0x34, 0x12, 0, 0, 0xcd, 0xab, 1, 0};
    shots::Log history{};
    history.records[21 % shots::capacity] = {21, 0, 1, 50, 2, 3, 0, 1, 287, 140, 0, 360, -35, 4};
    history.records[20 % shots::capacity] = {20, 0, 1, 40, 1, 0, 0, 0, 255, 99, 99, 0, shots::unknownWeight, 0};
    const auto state = homeAssistant::state(machine, status, doseStatus, history, UINT32_MAX, 1766322729, 10, bothGroups);
    assert(state.size() < 1400);
    for (auto expected : {R"("tea":"OFF")", R"("group1_taring":"ON")", R"("group2_extracting":"ON")",
                          R"("boiler_fill_warning":"ON")", R"("group1_no_flow":"OFF")", R"("group2_no_flow":"ON")",
                          R"("group1_button":"Right double")", R"("group2_cycle":10)", R"("group1_pulses":70000)",
                          R"("group1_target":4294967295)", R"("programming":"Group 2")", R"("scale_weight":-0.1)",
                          R"("scale_left_double":36.0)", R"("scale_right_double":100.0)", R"("uptime":4294967280)", R"("last_boot":"2025-12-21T13:12:09+00:00")",
                          R"("updating":"ON")", R"("backflush_cycles":10)", R"("dose_left_single":65537)",
                          R"("dose_left_double":300)", R"("dose_right_single":9999)", R"("dose_right_double":4660)",
                          R"("group1_calibration":0)", R"("group2_calibration":43981)", R"("shots":21)",
                          R"("last_shot_group":2)", R"("last_shot_button":"Right double")",
                          R"("last_shot_duration":28.7)", R"("last_shot_pulses":140)", R"("last_shot_weight":-3.5)"})
        assert(state.find(expected) != std::string::npos);
    puts(state.c_str());
    // A machine with one group head reports nothing for the other.
    const auto single = homeAssistant::state(machine, status, doseStatus, history, UINT32_MAX, 1766322729, 10, homeAssistant::groupOne);
    assert(single.find("group2_") == std::string::npos && single.find(R"("group1_no_flow":"OFF")") != std::string::npos &&
           single.find(R"("group1_pulses":70000)") != std::string::npos);
    puts(single.c_str());
    const auto second = homeAssistant::state(machine, status, doseStatus, history, UINT32_MAX, 1766322729, 10, homeAssistant::groupTwo);
    assert(second.find("group1_") == std::string::npos && second.find(R"("group2_no_flow":"ON")") != std::string::npos);
    status[0] = status[1] = status[2] = 0;
    assert(homeAssistant::state(machine, status, doseStatus, history, UINT32_MAX, 1766322729, 10, bothGroups) == state);
    status[4] = uint8_t(scale::Link::Stale);
    history.records[21 % shots::capacity] = {};
    const auto stale = homeAssistant::state(machine, status, doseStatus, history, 59, 0, 1, bothGroups);
    for (auto expected : {R"("scale_weight":null)", R"("uptime":0)", R"("last_boot":null)", R"("shots":20)", R"("last_shot_weight":null)", R"("last_shot_duration":25.5)"})
        assert(stale.find(expected) != std::string::npos);
    const auto empty = homeAssistant::state(machine, status, doseStatus, shots::Log{}, 59, 0, 1, bothGroups);
    for (auto expected : {R"("shots":0)", R"("last_shot_group":null)", R"("last_shot_button":null)", R"("last_shot_weight":null)"})
        assert(empty.find(expected) != std::string::npos);
    puts(stale.c_str());

    machine.programming = 255;
    machine.flags = 32;
    machine.one.cycle = 1;
    machine.two.button = 255;
    status[3] = status[4] = 255;
    history.records[20 % shots::capacity].button = 255;
    const auto unknown = homeAssistant::state(machine, status, doseStatus, history, 59, 0, 1, bothGroups);
    for (const auto *expected : {R"("programming":"Unknown")", R"("scale_mode":"Unknown")",
                                 R"("scale_link":"Unknown")", R"("last_shot_button":"Unknown")",
                                 R"("group2_button":"Unknown")", R"("group2_enabled":"OFF")",
                                 R"("group1_taring":"OFF")", R"("group2_taring":"OFF")"})
        assert(unknown.find(expected) != std::string::npos);
    machine.one.cycle = 0;
    machine.one.button = 5; // Continuous held is not taring.
    assert(homeAssistant::state(machine, status, doseStatus, history, 59, 0, 1, bothGroups).find(R"("group1_taring":"OFF")") != std::string::npos);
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
    if (key == "uptime")
        assert(json.find(R"("device_class":"duration","unit_of_measurement":"s","state_class":"total_increasing")") !=
                   std::string_view::npos &&
               json.find(R"("entity_category":"diagnostic")") != std::string_view::npos);
    if (key == "last_boot")
        assert(json.find(R"("device_class":"timestamp","entity_category":"diagnostic")") != std::string_view::npos);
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
        const auto key = checkConfig(topic, json, device, base, state);
        assert(keys.insert(key).second);
        checkCommand(topic, json, base, key, numbers, selects);
        puts(payload);
        return true;
    };
    assert(homeAssistant::discovery(device.c_str(), bothGroups, publish));
    assert(keys.size() == 45 && numbers == 9 && selects == 1);
    std::set<std::string, std::less<>> retired;
    for (auto key : {"scale_mode", "scale_left_single", "scale_left_double", "scale_right_single", "scale_right_double"})
        retired.insert("homeassistant/sensor/" + device + "/" + key + "/config");
    assert(cleared == retired);

    // A single-group machine removes the other group's entities with empty retained configs.
    keys.clear();
    cleared.clear();
    assert(homeAssistant::discovery(device.c_str(), homeAssistant::groupOne, publish));
    assert(keys.size() == 36);
    for (const auto &key : keys)
        assert(key.find("group2_") != 0);
    for (auto key : {"enabled", "extracting", "no_flow", "taring"})
        retired.insert("homeassistant/binary_sensor/" + device + "/group2_" + key + "/config");
    for (auto key : {"button", "cycle", "pulses", "target", "calibration"})
        retired.insert("homeassistant/sensor/" + device + "/group2_" + key + "/config");
    assert(cleared == retired);
    // A failed removal stops discovery.
    keys.clear();
    cleared.clear();
    const auto removal = "homeassistant/binary_sensor/" + device + "/group1_enabled/config";
    failTopic = removal.c_str();
    assert(!homeAssistant::discovery(device.c_str(), homeAssistant::groupTwo, publish));
    failTopic = nullptr;
    for (const auto &[suffix, count] : {std::pair{"binary_sensor", 1u}, {"sensor", 26u}})
    {
        keys.clear();
        cleared.clear();
        attempts = 0;
        const auto topic = std::string("homeassistant/") + suffix + "/" + device +
                           (count == 1 ? "/filling/config" : "/scale_mode/config");
        failTopic = topic.c_str();
        assert(!homeAssistant::discovery(device.c_str(), bothGroups, publish));
        assert(attempts == count);
    }
    failTopic = nullptr;
    attempts = 0;
    // The generic discovery API refuses an oversized document before publishing it.
    assert(!homeAssistant::discovery(std::string(1400, 'x').c_str(), bothGroups, publish));
    assert(!attempts);
}

int main()
{
    const uint8_t mac[] = {0, 1, 2, 3, 0xab, 0xff};
    testDiscovery(telemetry::deviceName(mac).data(), testState());
    using Kind = network::Command::Kind;
    auto parse = [](const char *key, const char *value) { return homeAssistant::command(key, value, strlen(value)); };
    auto is = [](network::Command c, Kind kind, uint8_t index, uint32_t value) {
        return c.kind == kind && c.index == index && c.value == value;
    };
    assert(is(parse("backflush", "1"), Kind::Cycles, 0, 1) && is(parse("backflush", "10"), Kind::Cycles, 0, 10));
    assert(is(parse("scale_mode", "Brew by weight"), Kind::Mode, 0, 1) && is(parse("scale_mode", "Volumetric"), Kind::Mode, 0, 0));
    assert(is(parse("scale_right_single", "36.5"), Kind::Target, 2, 365) && is(parse("scale_left_single", "1"), Kind::Target, 0, 10));
    assert(is(parse("scale_left_double", "100.0"), Kind::Target, 1, 1000) && is(parse("scale_right_double", "18.2"), Kind::Target, 3, 182));
    assert(is(parse("dose_right_double", "4294967295"), Kind::Dose, 3, UINT32_MAX) && is(parse("dose_left_double", "10000"), Kind::Dose, 1, 10000));
    for (auto [key, value] : {std::pair{"backflush", "0"}, {"backflush", "11"}, {"backflush", "01"}, {"backflush", "1.0"},
                              {"backflush", ""}, {"scale_mode", "volumetric"}, {"scale_left_single", "0.9"},
                              {"scale_left_single", "100.1"}, {"scale_left_single", "36.55"}, {"scale_left_single", "36.50"}, {"scale_left_single", "36."},
                              {".5", ".5"}, {"scale_left_single", ".5"}, {"scale_left_single", "-1"}, {"dose_left_single", "0"},
                              {"scale_left_single", "36./"}, {"scale_left_single", "36.:"}, {"dose_left_single", "10000000000"},
                              {"dose_left_single", "4294967296"}, {"dose_left_single", "12.0"}, {"dose_left_single", "3x"},
                              {"group1_pulses", "3"}, {"dose_middle", "3"}})
        assert(parse(key, value).kind == Kind::None);

    // Boot time rounds to the second and stays unset until SNTP has set the clock.
    assert(homeAssistant::bootTime(1'766'322'729'400'000, 3'000'000) == 1'766'322'726);
    assert(homeAssistant::bootTime(1'766'322'729'600'000, 3'000'000) == 1'766'322'727);
    assert(homeAssistant::bootTime(12'000'000, 3'000'000) == 0);

    const std::string prefix = "brewpilot/BrewPilot-1234/";
    assert(homeAssistant::topicKey(prefix + "dose_left_single/set", prefix) == "dose_left_single");
    for (const auto &topic : {prefix + "dose_left_single", prefix + "dose_left_single/state", prefix + "/set",
                              prefix + "set", prefix, std::string("brewpilot/Other-1234/backflush/set"),
                              std::string("homeassistant/BrewPilot-1234/backflush/set")})
        assert(homeAssistant::topicKey(topic, prefix).empty());
}
