#include "network/HomeAssistant.h"
#include <cassert>
#include <cstring>
#include <utility>
#include <cstdio>
#include <set>
#include <string_view>

static void checkCommand(std::string_view topic, std::string_view json, const std::string &base, const std::string &key,
                         unsigned &numbers, unsigned &selects)
{
    if (topic.find("homeassistant/number/") == 0)
    {
        ++numbers;
        const auto expected = key == "backflush_cycles" ? R"("min":1,"max":10,"step":1)" :
                              key.find("scale_") == 0  ? R"("min":1,"max":100,"step":0.1)" :
                                                         R"("min":1,"max":9999,"step":1)";
        assert(json.find(expected) != std::string_view::npos);
        assert(json.find(base + "/" + (key == "backflush_cycles" ? std::string("backflush") : key) + "/set") != std::string_view::npos);
    }
    else if (topic.find("homeassistant/select/") == 0)
    {
        ++selects;
        assert(key == "scale_mode" && json.find(base + "/scale_mode/set") != std::string_view::npos);
        assert(json.find(R"("options":["Volumetric","Brew by weight"])") != std::string_view::npos);
    }
    else
        assert(json.find("command_topic") == std::string_view::npos);
}

int main()
{
    const uint8_t mac[] = {0, 1, 2, 3, 0xab, 0xff};
    const std::string device = telemetry::deviceName(mac).data();
    const std::string base = "brewpilot/" + device;
    const telemetry::Snapshot machine{0xf3, 2, {3, 0, 70000, UINT32_MAX}, {6, 10, 12, 34}, true, true};
    scale::Status status{1, 9, 2, 1, 3, 1, 10, 0, 104, 1, 1, 2, 232, 3, 255, 255, 255, 255};
    // Doses 1, 300, 9999, 0x1234; group 2 calibrated at 0xABCD pulses per litre.
    const doses::Status doseStatus{1, 4, 0, 0, 0, 1, 0, 44, 1, 15, 39, 0x34, 0x12, 0, 0, 0xcd, 0xab};
    shots::Log history{};
    history.records[21 % shots::capacity] = {21, 0, 1, 50, 2, 3, 0, 1, 287, 140, 0, 360, -35, 4};
    history.records[20 % shots::capacity] = {20, 0, 1, 40, 1, 0, 0, 0, 255, 99, 99, 0, shots::unknownWeight, 0};
    const auto state = homeAssistant::state(machine, status, doseStatus, history, UINT32_MAX, 10);
    assert(state.size() < 1400);
    for (auto expected : {R"("tea":"OFF")", R"("boiler_fault":"ON")", R"("group1_taring":"ON")", R"("group2_extracting":"ON")",
                          R"("group1_button":"Right double")", R"("group2_cycle":10)", R"("group1_pulses":70000)",
                          R"("group1_target":4294967295)", R"("programming":"Group 2")", R"("scale_weight":-0.1)",
                          R"("scale_left_double":36.0)", R"("scale_right_double":100.0)", R"("uptime":4294967295)",
                          R"("updating":"ON")", R"("backflush_cycles":10)", R"("dose_left_single":1)",
                          R"("dose_left_double":300)", R"("dose_right_single":9999)", R"("dose_right_double":4660)",
                          R"("group1_calibration":0)", R"("group2_calibration":43981)", R"("shots":21)",
                          R"("last_shot_group":2)", R"("last_shot_button":"Right double")",
                          R"("last_shot_duration":28.7)", R"("last_shot_pulses":140)", R"("last_shot_weight":-3.5)"})
        assert(state.find(expected) != std::string::npos);
    puts(state.c_str());
    auto healthy = machine;
    healthy.boilerFault = false;
    const auto healthyState = homeAssistant::state(healthy, status, doseStatus, history, UINT32_MAX, 10);
    assert(healthyState.find(R"("boiler_fault":"OFF")") != std::string::npos &&
           healthyState.find(R"("filling":"ON")") != std::string::npos);
    status[0] = status[1] = status[2] = 0;
    assert(homeAssistant::state(machine, status, doseStatus, history, UINT32_MAX, 10) == state);
    status[4] = uint8_t(scale::Link::Stale);
    history.records[21 % shots::capacity] = {};
    const auto stale = homeAssistant::state(machine, status, doseStatus, history, 0, 1);
    for (auto expected : {R"("scale_weight":null)", R"("shots":20)", R"("last_shot_weight":null)", R"("last_shot_duration":25.5)"})
        assert(stale.find(expected) != std::string::npos);
    const auto empty = homeAssistant::state(machine, status, doseStatus, shots::Log{}, 0, 1);
    for (auto expected : {R"("shots":0)", R"("last_shot_group":null)", R"("last_shot_button":null)", R"("last_shot_weight":null)"})
        assert(empty.find(expected) != std::string::npos);
    puts(stale.c_str());

    std::set<std::string, std::less<>> keys;
    std::set<std::string, std::less<>> cleared;
    unsigned numbers = 0, selects = 0;
    auto publish = [&device, &keys, &cleared, &base, &state, &numbers, &selects](std::string_view topic, const char *payload) {
        const std::string_view json(payload);
        if (json.empty())
        {
            // An empty retained config removes the sensor an older firmware announced under this key.
            assert(cleared.insert(std::string(topic)).second);
            return true;
        }
        const auto prefix = topic.find("/" + device + "/");
        assert(prefix != std::string::npos && topic.find("homeassistant/") == 0);
        const auto start = prefix + device.size() + 2;
        const std::string key(topic.substr(start, topic.find('/', start) - start));
        assert(keys.insert(key).second && topic.substr(start) == key + "/config");
        assert(json.size() < 1400 && json.find(device + "_" + key) != std::string::npos);
        assert(json.find(base + "/availability") != std::string::npos);
        assert(json.find(base + "/state") != std::string::npos);
        assert(json.find("{{ value_json." + key + " }}") != std::string::npos);
        assert(state.find("\"" + key + "\":") != std::string::npos);
        if (key == "boiler_fault")
            assert(topic.find("homeassistant/binary_sensor/") == 0 &&
                   json.find(R"("device_class":"problem")") != std::string_view::npos);
        checkCommand(topic, json, base, key, numbers, selects);
        puts(payload);
        return true;
    };
    assert(homeAssistant::discovery(device.c_str(), publish));
    assert(keys.size() == 42 && numbers == 9 && selects == 1);
    std::set<std::string, std::less<>> retired;
    for (auto key : {"scale_mode", "scale_left_single", "scale_left_double", "scale_right_single", "scale_right_double"})
        retired.insert("homeassistant/sensor/" + device + "/" + key + "/config");
    assert(cleared == retired);
    int attempts = 0;
    assert(!homeAssistant::discovery(device.c_str(), [&](const char *, const char *) { return ++attempts != 3; }));
    assert(attempts == 3);

    using Kind = network::Command::Kind;
    auto parse = [](const char *key, const char *value) { return homeAssistant::command(key, value, strlen(value)); };
    auto is = [](network::Command c, Kind kind, uint8_t index, uint16_t value) {
        return c.kind == kind && c.index == index && c.value == value;
    };
    assert(is(parse("backflush", "1"), Kind::Cycles, 0, 1) && is(parse("backflush", "10"), Kind::Cycles, 0, 10));
    assert(is(parse("scale_mode", "Brew by weight"), Kind::Mode, 0, 1) && is(parse("scale_mode", "Volumetric"), Kind::Mode, 0, 0));
    assert(is(parse("scale_right_single", "36.5"), Kind::Target, 2, 365) && is(parse("scale_left_single", "1"), Kind::Target, 0, 10));
    assert(is(parse("scale_left_double", "100.0"), Kind::Target, 1, 1000) && is(parse("scale_right_double", "18.2"), Kind::Target, 3, 182));
    assert(is(parse("dose_right_double", "9999"), Kind::Dose, 3, 9999) && is(parse("dose_left_double", "250"), Kind::Dose, 1, 250));
    for (auto [key, value] : {std::pair{"backflush", "0"}, {"backflush", "11"}, {"backflush", "01"}, {"backflush", "1.0"},
                              {"backflush", ""}, {"scale_mode", "volumetric"}, {"scale_left_single", "0.9"},
                              {"scale_left_single", "100.1"}, {"scale_left_single", "36.55"}, {"scale_left_single", "36.50"}, {"scale_left_single", "36."},
                              {".5", ".5"}, {"scale_left_single", ".5"}, {"scale_left_single", "-1"}, {"dose_left_single", "0"},
                              {"dose_left_single", "10000"}, {"dose_left_single", "12.0"}, {"dose_left_single", "3x"},
                              {"group1_pulses", "3"}, {"dose_middle", "3"}})
        assert(parse(key, value).kind == Kind::None);

    const std::string prefix = "brewpilot/BrewPilot-1234/";
    assert(homeAssistant::topicKey(prefix + "dose_left_single/set", prefix) == "dose_left_single");
    for (const auto &topic : {prefix + "dose_left_single", prefix + "dose_left_single/state", prefix + "/set",
                              prefix + "set", prefix, std::string("brewpilot/Other-1234/backflush/set"),
                              std::string("homeassistant/BrewPilot-1234/backflush/set")})
        assert(homeAssistant::topicKey(topic, prefix).empty());
}
