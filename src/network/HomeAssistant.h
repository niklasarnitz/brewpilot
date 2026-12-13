#pragma once

#include "ble/Scale.h"
#include "ble/Telemetry.h"
#include <iterator>
#include <string>

namespace homeAssistant
{
// The caller publishes each config retained, before the first state message.
template <typename Publish>
bool discovery(const char *device, Publish publish)
{
    enum Kind { Sensor, Binary, Weight, Duration, Number };
    static constexpr struct Entity
    {
        const char *key;
        const char *name;
        Kind kind;
    } entities[] = {
        {"filling", "Boiler filling", Binary},
        {"pump", "Pump", Binary},
        {"tea", "Hot water", Binary},
        {"meters", "Flow meters enabled", Binary},
        {"updating", "Firmware update in progress", Binary},
        {"programming", "Programming target", Sensor},
        {"group1_enabled", "Group 1 enabled", Binary},
        {"group1_extracting", "Group 1 extracting", Binary},
        {"group1_taring", "Group 1 taring", Binary},
        {"group1_button", "Group 1 button", Sensor},
        {"group1_cycle", "Group 1 backflush cycle", Sensor},
        {"group1_pulses", "Group 1 pulses", Sensor},
        {"group1_target", "Group 1 target pulses", Sensor},
        {"group2_enabled", "Group 2 enabled", Binary},
        {"group2_extracting", "Group 2 extracting", Binary},
        {"group2_taring", "Group 2 taring", Binary},
        {"group2_button", "Group 2 button", Sensor},
        {"group2_cycle", "Group 2 backflush cycle", Sensor},
        {"group2_pulses", "Group 2 pulses", Sensor},
        {"group2_target", "Group 2 target pulses", Sensor},
        {"scale_mode", "Scale mode", Sensor},
        {"scale_link", "Scale connection", Sensor},
        {"scale_left_single", "Left single target", Weight},
        {"scale_left_double", "Left double target", Weight},
        {"scale_right_single", "Right single target", Weight},
        {"scale_right_double", "Right double target", Weight},
        {"scale_weight", "Scale weight", Weight},
        {"uptime", "Uptime", Duration},
        {"backflush_cycles", "Backflush cycles", Number},
    };

    const std::string base = std::string("brewpilot/") + device;
    std::string topic, json;
    topic.reserve(100);
    json.reserve(768);
    for (const auto &entity : entities)
    {
        topic = "homeassistant/";
        topic += entity.kind == Binary ? "binary_sensor" : entity.kind == Number ? "number" : "sensor";
        topic.append("/").append(device).append("/").append(entity.key).append("/config");

        json = R"({"name":")";
        json.append(entity.name).append(R"(","unique_id":")").append(device).append("_").append(entity.key);
        json.append(R"(","state_topic":")").append(base).append("/state");
        json.append(R"(","availability_topic":")").append(base).append("/availability");
        json.append(R"(","device":{"identifiers":[")").append(device).append(R"("],"name":")").append(device);
        json.append(R"(","manufacturer":"BrewPilot","model":")").append(telemetry::machine);
        json.append(R"(","sw_version":")").append(BREWPILOT_FIRMWARE_VERSION);
        json.append(R"(","hw_version":")").append(BREWPILOT_PCB_REV);
        json.append(R"("},"value_template":"{{ value_json.)").append(entity.key).append(" }}\"");
        if (entity.kind == Weight)
            json += R"(,"device_class":"weight","unit_of_measurement":"g")";
        if (entity.kind == Duration)
            json += R"(,"device_class":"duration","unit_of_measurement":"s")";
        if (entity.kind == Number)
        {
            json.append(R"(,"command_topic":")").append(base).append("/backflush/set\"");
            json += R"(,"command_template":"{{ value | int }}","min":1,"max":10,"step":1)";
        }
        json += '}';
        if (json.size() >= 1400 || !publish(topic.c_str(), json.c_str()))
            return false;
    }
    return true;
}

inline std::string state(const telemetry::Snapshot &machine, const scale::Status &scaleStatus,
                         uint32_t uptime, uint8_t cycles)
{
    static constexpr const char *buttons[] = {"Left single", "Left double", "Right single", "Right double",
                                               "Continuous", "Continuous held", "Backflush", "None"};
    static constexpr const char *programming[] = {"Off", "Group 1", "Group 2", "Hot water"};
    static constexpr const char *modes[] = {"Volumetric", "Brew by weight", "Program by weight"};
    static constexpr const char *links[] = {"Off", "Searching", "Connecting", "Connected", "Signal lost"};
    static constexpr const char *targets[] = {"scale_left_single", "scale_left_double",
                                              "scale_right_single", "scale_right_double"};
    std::string json;
    json.reserve(768);
    json = '{';
    auto field = [&](const char *key) -> std::string & {
        if (json.size() > 1)
            json += ',';
        return json.append("\"").append(key).append("\":");
    };
    auto binary = [&](const char *key, bool on) { field(key) += on ? "\"ON\"" : "\"OFF\""; };
    auto label = [&](const char *key, const auto &labels, unsigned index) {
        field(key).append("\"").append(index < std::size(labels) ? labels[index] : "Unknown").append("\"");
    };
    auto grams = [&](const char *key, int32_t tenths) {
        const uint32_t magnitude = tenths < 0 ? 0u - uint32_t(tenths) : uint32_t(tenths);
        field(key);
        if (tenths < 0)
            json += '-';
        json += std::to_string(magnitude / 10);
        json += '.';
        json += char('0' + magnitude % 10);
    };

    binary("filling", machine.flags & 1);
    binary("pump", machine.flags & 2);
    binary("tea", machine.flags & 4);
    binary("meters", machine.flags & 128);
    binary("updating", machine.updatingFirmware);
    label("programming", programming, machine.programming);
    for (unsigned i = 0; i < 2; ++i)
    {
        const auto &group = i == 0 ? machine.one : machine.two;
        const bool enabled = machine.flags & (32 << i);
        const bool extracting = machine.flags & (8 << i);
        binary(i ? "group2_enabled" : "group1_enabled", enabled);
        binary(i ? "group2_extracting" : "group1_extracting", extracting);
        binary(i ? "group2_taring" : "group1_taring", enabled && !extracting && !group.cycle && group.button <= 4);
        label(i ? "group2_button" : "group1_button", buttons, group.button);
        field(i ? "group2_cycle" : "group1_cycle") += std::to_string(group.cycle);
        field(i ? "group2_pulses" : "group1_pulses") += std::to_string(group.current);
        field(i ? "group2_target" : "group1_target") += std::to_string(group.target);
    }

    // ScaleControl::status packs four little-endian targets and a signed weight in tenths of a gram.
    label("scale_mode", modes, scaleStatus[3]);
    label("scale_link", links, scaleStatus[4]);
    auto readLE16 = [&](unsigned offset) { return scaleStatus[offset] | (uint32_t(scaleStatus[offset + 1]) << 8); };
    for (unsigned i = 0; i < 4; ++i)
        grams(targets[i], readLE16(6 + 2 * i));
    if (scaleStatus[4] == uint8_t(scale::Link::Ready))
        grams("scale_weight", int32_t(readLE16(14) | (readLE16(16) << 16)));
    else
        field("scale_weight") += "null";
    field("uptime") += std::to_string(uptime);
    field("backflush_cycles") += std::to_string(cycles);
    json += '}';
    return json;
}
} // namespace homeAssistant
