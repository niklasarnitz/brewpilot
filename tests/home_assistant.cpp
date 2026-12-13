#include "network/HomeAssistant.h"
#include <cassert>
#include <cstdio>
#include <set>

int main()
{
    const uint8_t mac[] = {0, 1, 2, 3, 0xab, 0xff};
    const std::string device = telemetry::deviceName(mac).data();
    const std::string base = "brewpilot/" + device;
    const telemetry::Snapshot machine{0xf3, 2, {3, 0, 70000, UINT32_MAX}, {6, 10, 12, 34}, true};
    scale::Status status{1, 9, 2, 1, 3, 1, 10, 0, 104, 1, 1, 2, 232, 3, 255, 255, 255, 255};
    const auto state = homeAssistant::state(machine, status, UINT32_MAX, 10);
    assert(state.size() < 1400);
    for (auto expected : {R"("tea":"OFF")", R"("group1_taring":"ON")", R"("group2_extracting":"ON")",
                          R"("group1_button":"Right double")", R"("group2_cycle":10)", R"("group1_pulses":70000)",
                          R"("group1_target":4294967295)", R"("programming":"Group 2")", R"("scale_weight":-0.1)",
                          R"("scale_left_double":36.0)", R"("scale_right_double":100.0)", R"("uptime":4294967295)",
                          R"("updating":"ON")", R"("backflush_cycles":10)"})
        assert(state.find(expected) != std::string::npos);
    puts(state.c_str());
    status[0] = status[1] = status[2] = 0;
    assert(homeAssistant::state(machine, status, UINT32_MAX, 10) == state);
    status[4] = uint8_t(scale::Link::Stale);
    const auto stale = homeAssistant::state(machine, status, 0, 1);
    assert(stale.find(R"("scale_weight":null)") != std::string::npos);
    puts(stale.c_str());

    std::set<std::string> keys;
    unsigned numbers = 0;
    auto publish = [&](const std::string &topic, const std::string &json) {
        const auto prefix = topic.find("/" + device + "/");
        assert(prefix != std::string::npos && topic.find("homeassistant/") == 0);
        const auto start = prefix + device.size() + 2;
        const auto key = topic.substr(start, topic.find('/', start) - start);
        assert(keys.insert(key).second && topic.substr(start) == key + "/config");
        assert(json.size() < 1400 && json.find(device + "_" + key) != std::string::npos);
        assert(json.find(base + "/availability") != std::string::npos);
        assert(json.find(base + "/state") != std::string::npos);
        assert(json.find("{{ value_json." + key + " }}") != std::string::npos);
        assert(state.find("\"" + key + "\":") != std::string::npos);
        if (topic.find("homeassistant/number/") == 0)
        {
            ++numbers;
            assert(key == "backflush_cycles" && json.find(base + "/backflush/set") != std::string::npos);
            assert(json.find(R"("min":1,"max":10,"step":1)") != std::string::npos);
        }
        else
            assert(json.find("command_topic") == std::string::npos);
        puts(json.c_str());
        return true;
    };
    assert(homeAssistant::discovery(device.c_str(), publish));
    assert(keys.size() == 29 && numbers == 1);
    int attempts = 0;
    assert(!homeAssistant::discovery(device.c_str(), [&](const char *, const char *) { return ++attempts != 3; }));
    assert(attempts == 3);
}
