#pragma once

#include "ble/Backflush.h"
#include "ble/Doses.h"
#include "ble/Scale.h"
#include "ble/Shots.h"
#include "network/Command.h"
#include <algorithm>
#include <ctime>
#include "ble/Telemetry.h"
#include <iterator>
#include <string>
#include <string_view>

namespace homeAssistant
{
// Bits of the group heads a machine has, as discovery and state take them.
constexpr uint8_t groupOne = 1;
constexpr uint8_t groupTwo = 2;

// The caller publishes each config retained, before the first state message. A group the machine lacks gets an
// empty retained config instead, which removes the entity an older firmware announced for it.
template <typename Publish>
bool discovery(const char *device, uint8_t groups, Publish publish)
{
    enum class Kind { Sensor, Binary, Problem, Weight, Duration, Uptime, Timestamp, Pulses, Cycles, Mode, Target, Dose };
    struct Entity
    {
        const char *key;
        const char *name;
        Kind kind;
        // Firmware 0.1 announced this key as a sensor; an empty retained config removes it.
        const char *retired = nullptr;
        // The group head this entity describes, or 0 for the whole machine.
        uint8_t group = 0;
    };
    static constexpr Entity entities[] = {
        {"filling", "Boiler filling", Kind::Binary},
        {"boiler_fill_warning", "Boiler filling too long", Kind::Problem},
        {"pump", "Pump", Kind::Binary},
        {"tea", "Hot water", Kind::Binary},
        {"meters", "Flow meters enabled", Kind::Binary},
        {"updating", "Firmware update in progress", Kind::Binary},
        {"programming", "Programming target", Kind::Sensor},
        {"group1_enabled", "Group 1 enabled", Kind::Binary, nullptr, groupOne},
        {"group1_extracting", "Group 1 extracting", Kind::Binary, nullptr, groupOne},
        {"group1_no_flow", "Group 1 no flow", Kind::Problem, nullptr, groupOne},
        {"group1_taring", "Group 1 taring", Kind::Binary, nullptr, groupOne},
        {"group1_button", "Group 1 button", Kind::Sensor, nullptr, groupOne},
        {"group1_cycle", "Group 1 backflush cycle", Kind::Sensor, nullptr, groupOne},
        {"group1_pulses", "Group 1 pulses", Kind::Sensor, nullptr, groupOne},
        {"group1_target", "Group 1 target pulses", Kind::Sensor, nullptr, groupOne},
        {"group1_calibration", "Group 1 pulses per litre", Kind::Sensor, nullptr, groupOne},
        {"group2_enabled", "Group 2 enabled", Kind::Binary, nullptr, groupTwo},
        {"group2_extracting", "Group 2 extracting", Kind::Binary, nullptr, groupTwo},
        {"group2_no_flow", "Group 2 no flow", Kind::Problem, nullptr, groupTwo},
        {"group2_taring", "Group 2 taring", Kind::Binary, nullptr, groupTwo},
        {"group2_button", "Group 2 button", Kind::Sensor, nullptr, groupTwo},
        {"group2_cycle", "Group 2 backflush cycle", Kind::Sensor, nullptr, groupTwo},
        {"group2_pulses", "Group 2 pulses", Kind::Sensor, nullptr, groupTwo},
        {"group2_target", "Group 2 target pulses", Kind::Sensor, nullptr, groupTwo},
        {"group2_calibration", "Group 2 pulses per litre", Kind::Sensor, nullptr, groupTwo},
        {"scale_mode", "Scale mode", Kind::Mode, "scale_mode"},
        {"scale_link", "Scale connection", Kind::Sensor},
        {"scale_left_single", "Left single target", Kind::Target, "scale_left_single"},
        {"scale_left_double", "Left double target", Kind::Target, "scale_left_double"},
        {"scale_right_single", "Right single target", Kind::Target, "scale_right_single"},
        {"scale_right_double", "Right double target", Kind::Target, "scale_right_double"},
        {"scale_weight", "Scale weight", Kind::Weight},
        {"dose_left_single", "Left single dose", Kind::Dose},
        {"dose_left_double", "Left double dose", Kind::Dose},
        {"dose_right_single", "Right single dose", Kind::Dose},
        {"dose_right_double", "Right double dose", Kind::Dose},
        {"shots", "Shots recorded", Kind::Sensor},
        {"last_shot_group", "Last shot group", Kind::Sensor},
        {"last_shot_button", "Last shot button", Kind::Sensor},
        {"last_shot_duration", "Last shot duration", Kind::Duration},
        {"last_shot_pulses", "Last shot pulses", Kind::Pulses},
        {"last_shot_weight", "Last shot weight", Kind::Weight},
        {"uptime", "Uptime", Kind::Uptime},
        {"last_boot", "Last boot", Kind::Timestamp},
        {"backflush_cycles", "Backflush cycles", Kind::Cycles},
    };

    const std::string base = std::string("brewpilot/") + device;
    std::string topic, json;
    topic.reserve(100);
    json.reserve(768);
    const auto range = [&json](unsigned low, unsigned high, const char *step) {
        json.append(R"(,"min":)").append(std::to_string(low)).append(R"(,"max":)").append(std::to_string(high)).append(step);
    };
    for (const auto &entity : entities)
    {
        if (entity.kind == Kind::Binary || entity.kind == Kind::Problem)
            topic = "homeassistant/binary_sensor";
        else if (entity.kind == Kind::Mode)
            topic = "homeassistant/select";
        else if (entity.kind >= Kind::Cycles)
            topic = "homeassistant/number";
        else
            topic = "homeassistant/sensor";
        topic.append("/").append(device).append("/").append(entity.key).append("/config");
        if (entity.group && !(groups & entity.group))
        {
            if (!publish(topic.c_str(), ""))
                return false;
            continue;
        }
        if (entity.retired)
        {
            const std::string retired = std::string("homeassistant/sensor/") + device + "/" + entity.retired + "/config";
            if (!publish(retired.c_str(), ""))
                return false;
        }

        json = R"({"name":")";
        json.append(entity.name).append(R"(","unique_id":")").append(device).append("_").append(entity.key);
        json.append(R"(","state_topic":")").append(base).append("/state");
        json.append(R"(","availability_topic":")").append(base).append("/availability");
        json.append(R"(","device":{"identifiers":[")").append(device).append(R"("],"name":")").append(device);
        json.append(R"(","manufacturer":"BrewPilot","model":")").append(telemetry::machine);
        json.append(R"(","sw_version":")").append(BREWPILOT_FIRMWARE_VERSION);
        json.append(R"(","hw_version":")").append(BREWPILOT_PCB_REV);
        json.append(R"("},"value_template":"{{ value_json.)").append(entity.key).append(" }}\"");
        if (entity.kind >= Kind::Cycles)
        {
            // Backflush keeps the topic of firmware 0.1.
            json.append(R"(,"command_topic":")").append(base).append("/");
            json.append(entity.kind == Kind::Cycles ? "backflush" : entity.key).append("/set\"");
        }
        if (entity.kind == Kind::Weight || entity.kind == Kind::Target)
            json += R"(,"device_class":"weight","unit_of_measurement":"g")";
        if (entity.kind == Kind::Duration || entity.kind == Kind::Uptime)
            json += R"(,"device_class":"duration","unit_of_measurement":"s")";
        if (entity.kind == Kind::Uptime)
            json += R"(,"state_class":"total_increasing")";
        if (entity.kind == Kind::Timestamp)
            json += R"(,"device_class":"timestamp")";
        if (entity.kind == Kind::Uptime || entity.kind == Kind::Timestamp)
            json += R"(,"entity_category":"diagnostic")";
        if (entity.kind == Kind::Problem)
            json += R"(,"device_class":"problem")";
        if (entity.kind == Kind::Pulses || entity.kind == Kind::Dose)
            json += R"(,"unit_of_measurement":"pulses")";
        if (entity.kind == Kind::Cycles || entity.kind == Kind::Dose)
            json += R"(,"command_template":"{{ value | int }}")";
        if (entity.kind == Kind::Cycles)
            range(backflush::minCount, backflush::maxCount, R"(,"step":1)");
        if (entity.kind == Kind::Target)
            range(scale::minTarget / 10, scale::maxTarget / 10, R"(,"step":0.1,"mode":"box")");
        if (entity.kind == Kind::Dose)
            range(1, UINT32_MAX, R"(,"step":1,"mode":"box")");
        if (entity.kind == Kind::Mode)
            json += R"(,"options":["Volumetric","Brew by weight"])";
        json += '}';
        if (json.size() >= 1400 || !publish(topic.c_str(), json.c_str()))
            return false;
    }
    return true;
}

// The key of a command topic <prefix><key>/set, where prefix is brewpilot/<device>/; empty for any other topic.
inline std::string topicKey(std::string_view topic, std::string_view prefix)
{
    constexpr std::string_view suffix = "/set";
    if (topic.size() <= prefix.size() + suffix.size() || topic.substr(0, prefix.size()) != prefix ||
        topic.substr(topic.size() - suffix.size()) != suffix)
        return {};
    return std::string(topic.substr(prefix.size(), topic.size() - prefix.size() - suffix.size()));
}

// A setting from the topic brewpilot/<device>/<key>/set, or Kind::None when invalid.
inline network::Command command(const std::string &key, const char *data, size_t length)
{
    using Kind = network::Command::Kind;
    static constexpr const char *suffixes[] = {"left_single", "left_double", "right_single", "right_double"};
    const std::string value(data, length);
    if (key == "scale_mode")
    {
        if (value == "Volumetric" || value == "Brew by weight")
            return {Kind::Mode, 0, uint16_t(value != "Volumetric")};
        return {};
    }
    // Whole numbers without leading zeros; weights also take one decimal, as Home Assistant sends "36.5".
    auto parse = [&](bool tenths, uint32_t low, uint32_t high) -> uint32_t {
        const auto whole = value.substr(0, value.find_first_not_of("0123456789"));
        const auto rest = value.substr(whole.size());
        const bool decimal = tenths && rest.size() == 2 && rest[0] == '.' && rest[1] >= '0' && rest[1] <= '9';
        if (whole.empty() || whole.size() > 10 || (whole.size() > 1 && whole[0] == '0') || (!rest.empty() && !decimal))
            return 0;
        const uint64_t number = std::stoull(whole) * (tenths ? 10 : 1) + (decimal ? rest[1] - '0' : 0);
        return number >= low && number <= high ? uint32_t(number) : 0;
    };
    if (key == "backflush")
    {
        const auto count = parse(false, backflush::minCount, backflush::maxCount);
        return count ? network::Command{Kind::Cycles, 0, count} : network::Command{};
    }
    for (uint8_t i = 0; i < 4; ++i)
    {
        if (key == std::string("scale_") + suffixes[i])
        {
            const auto tenths = parse(true, scale::minTarget, scale::maxTarget);
            return tenths ? network::Command{Kind::Target, i, tenths} : network::Command{};
        }
        if (key == std::string("dose_") + suffixes[i])
        {
            const auto pulses = parse(false, 1, UINT32_MAX);
            return pulses ? network::Command{Kind::Dose, i, pulses} : network::Command{};
        }
    }
    return {};
}

struct StateWriter
{
    std::string &json;

    std::string &field(const char *key)
    {
        if (json.size() > 1)
            json += ',';
        return json.append("\"").append(key).append("\":");
    }

    // An ISO 8601 UTC time, or null for 0 while the clock is unset.
    void timestamp(const char *key, time_t when)
    {
        if (!when)
        {
            field(key) += "null";
            return;
        }
        // Every time after the SNTP threshold fits the text, so neither call can fail.
        std::tm utc{};
        char text[32];
        gmtime_r(&when, &utc);
        std::strftime(text, sizeof(text), "\"%Y-%m-%dT%H:%M:%S+00:00\"", &utc);
        field(key) += text;
    }

    void binary(const char *key, bool on) { field(key) += on ? "\"ON\"" : "\"OFF\""; }

    template <typename Labels>
    void label(const char *key, const Labels &labels, unsigned index)
    {
        field(key).append("\"").append(index < std::size(labels) ? labels[index] : "Unknown").append("\"");
    }

    void grams(const char *key, int32_t tenths)
    {
        const uint32_t magnitude = tenths < 0 ? 0u - uint32_t(tenths) : uint32_t(tenths);
        field(key);
        if (tenths < 0)
            json += '-';
        json += std::to_string(magnitude / 10);
        json += '.';
        json += char('0' + magnitude % 10);
    }

    static constexpr const char *buttons[] = {"Left single", "Left double", "Right single", "Right double",
                                               "Continuous", "Continuous held", "Backflush", "None"};

    void writeGroup(const telemetry::Group &group, uint8_t flags, unsigned i, uint16_t calibration)
    {
        const bool enabled = flags & (32 << i);
        const bool extracting = flags & (8 << i);
        binary(i ? "group2_enabled" : "group1_enabled", enabled);
        binary(i ? "group2_extracting" : "group1_extracting", extracting);
        binary(i ? "group2_taring" : "group1_taring", enabled && !extracting && !group.cycle && group.button <= 4);
        label(i ? "group2_button" : "group1_button", buttons, group.button);
        field(i ? "group2_cycle" : "group1_cycle") += std::to_string(group.cycle);
        field(i ? "group2_pulses" : "group1_pulses") += std::to_string(group.current);
        field(i ? "group2_target" : "group1_target") += std::to_string(group.target);
        field(i ? "group2_calibration" : "group1_calibration") += std::to_string(calibration);
    }

    // ScaleControl::status packs four little-endian targets and a signed weight in tenths of a gram.
    void writeScale(const scale::Status &status)
    {
        static constexpr const char *modes[] = {"Volumetric", "Brew by weight"};
        static constexpr const char *links[] = {"Off", "Searching", "Connecting", "Connected", "Signal lost"};
        static constexpr const char *targets[] = {"scale_left_single", "scale_left_double",
                                                  "scale_right_single", "scale_right_double"};
        label("scale_mode", modes, status[3]);
        label("scale_link", links, status[4]);
        auto readLE16 = [&status](unsigned offset) { return status[offset] | (uint32_t(status[offset + 1]) << 8); };
        for (unsigned i = 0; i < std::size(targets); ++i)
            grams(targets[i], readLE16(6 + 2 * i));
        if (status[4] == uint8_t(scale::Link::Ready))
            grams("scale_weight", int32_t(readLE16(14) | (readLE16(16) << 16)));
        else
            field("scale_weight") += "null";
    }

    void writeDoses(const doses::Status &status)
    {
        static constexpr const char *keys[] = {"dose_left_single", "dose_left_double",
                                               "dose_right_single", "dose_right_double"};
        for (unsigned i = 0; i < std::size(keys); ++i)
            field(keys[i]) += std::to_string(doses::pulses(status, i));
    }

    void writeShots(const shots::Log &history)
    {
        const auto newest = shots::newest(history);
        field("shots") += std::to_string(newest);
        if (!newest)
        {
            for (auto key : {"last_shot_group", "last_shot_button", "last_shot_duration", "last_shot_pulses", "last_shot_weight"})
                field(key) += "null";
            return;
        }
        const auto &shot = history.records[newest % shots::capacity];
        field("last_shot_group") += std::to_string(shot.group);
        label("last_shot_button", buttons, shot.button);
        field("last_shot_duration");
        json.append(std::to_string(shot.durationTenths / 10)).append(".").append(1, char('0' + shot.durationTenths % 10));
        field("last_shot_pulses") += std::to_string(shot.pulses);
        if (shot.weight == shots::unknownWeight)
            field("last_shot_weight") += "null";
        else
            grams("last_shot_weight", shot.weight);
    }
};

// The wall clock at boot, rounded to the second, from the current time and uptime in microseconds; 0 while
// the clock still reads its unset value from before SNTP.
inline time_t bootTime(int64_t nowUs, int64_t uptimeUs)
{
    return nowUs > 1700000000LL * 1000000 ? time_t((nowUs - uptimeUs + 500000) / 1000000) : 0;
}

inline std::string state(const telemetry::Snapshot &machine, const scale::Status &scaleStatus,
                         const doses::Status &doseStatus, const shots::Log &history, uint32_t uptime, time_t boot,
                         uint8_t cycles, uint8_t groups)
{
    static constexpr const char *programming[] = {"Off", "Group 1", "Group 2", "Hot water"};
    std::string json;
    json.reserve(768);
    json = '{';
    StateWriter writer{json};
    writer.binary("filling", machine.flags & 1);
    writer.binary("boiler_fill_warning", machine.boilerFillWarning);
    if (groups & groupOne)
        writer.binary("group1_no_flow", machine.one.noFlow);
    if (groups & groupTwo)
        writer.binary("group2_no_flow", machine.two.noFlow);
    writer.binary("pump", machine.flags & 2);
    writer.binary("tea", machine.flags & 4);
    writer.binary("meters", machine.flags & 128);
    writer.binary("updating", machine.updatingFirmware);
    writer.label("programming", programming, machine.programming);
    if (groups & groupOne)
        writer.writeGroup(machine.one, machine.flags, 0, doseStatus[13] | (doseStatus[14] << 8));
    if (groups & groupTwo)
        writer.writeGroup(machine.two, machine.flags, 1, doseStatus[15] | (doseStatus[16] << 8));
    writer.writeScale(scaleStatus);
    writer.writeDoses(doseStatus);
    writer.writeShots(history);
    // Whole minutes, like ESPHome's 60 s uptime sensor, so Home Assistant records one change a minute, not one a second.
    writer.field("uptime") += std::to_string(uptime / 60 * 60);
    writer.timestamp("last_boot", boot);
    writer.field("backflush_cycles") += std::to_string(cycles);
    json += '}';
    return json;
}
} // namespace homeAssistant
