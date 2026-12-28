#pragma once

#include "domain/Scale.h"
#include "domain/Shots.h"
#include "protocol/Telemetry.h"
#include "config/SelectedMachine.h"
#include "network/HomeAssistantDetails.h"
#include "utils/Json.h"
#include <cstdio>
#include <ctime>
#include <iterator>
#include <string>
#include <string_view>

namespace homeAssistant
{
// Entity keys of the weight and pulse targets, in dose order.
inline constexpr const char *weightKeys[] = {"scale_left_single", "scale_left_double", "scale_right_single", "scale_right_double"};
inline constexpr const char *pulseKeys[] = {"dose_left_single", "dose_left_double", "dose_right_single", "dose_right_double"};

enum class EntityKind { Sensor, Binary, Problem, Weight, Duration, Uptime, Timestamp, Pulses, Target, Dose };

inline const char *component(EntityKind kind)
{
    if (kind == EntityKind::Binary || kind == EntityKind::Problem)
        return "binary_sensor";
    return kind >= EntityKind::Target ? "number" : "sensor";
}

inline void entityProperties(std::string &json, EntityKind kind, std::string_view base, std::string_view key)
{
    using Kind = EntityKind;
    const auto range = [&json](unsigned low, unsigned high, const char *step) {
        json.append(R"(,"min":)").append(std::to_string(low)).append(R"(,"max":)").append(std::to_string(high)).append(step);
    };
    if (kind >= Kind::Target)
        json.append(R"(,"command_topic":")").append(base).append("/").append(key).append("/set\"");
    if (kind == Kind::Weight || kind == Kind::Target)
        json += R"(,"device_class":"weight","unit_of_measurement":"g")";
    if (kind == Kind::Duration || kind == Kind::Uptime)
        json += R"(,"device_class":"duration","unit_of_measurement":"s")";
    if (kind == Kind::Uptime)
        json += R"(,"state_class":"total_increasing")";
    if (kind == Kind::Timestamp)
        json += R"(,"device_class":"timestamp")";
    if (kind == Kind::Uptime || kind == Kind::Timestamp)
        json += R"(,"entity_category":"diagnostic")";
    if (kind == Kind::Problem)
        json += R"(,"device_class":"problem")";
    if (kind == Kind::Pulses || kind == Kind::Dose)
        json += R"(,"unit_of_measurement":"pulses")";
    if (kind == Kind::Dose)
        json += R"(,"command_template":"{{ value | int }}")";
    if (kind == Kind::Target)
        range(minDoseWeightTenths / 10, maxDoseWeightTenths / 10, R"(,"step":0.1,"mode":"box")");
    if (kind == Kind::Dose)
        range(1, UINT32_MAX, R"(,"step":1,"mode":"box")");
    json += '}';
}

// The caller publishes each config retained, before the first state message.
inline bool discovery(const char *device, const char *displayName, const PublishConfig &publish,
                      std::string_view ticket = {}, uint32_t revision = 0)
{
    using Kind = EntityKind;
    struct Entity
    {
        const char *key;
        const char *name;
        Kind kind;
    };
    static constexpr Entity entities[] = {
        {"filling", "Boiler filling", Kind::Binary},
        {"boiler_fill_warning", "Boiler filling too long", Kind::Problem},
        {"pump", "Pump", Kind::Binary},
        {"hot_water", "Hot water", Kind::Binary},
        {"meters", "Flow meters enabled", Kind::Binary},
        {"updating", "Firmware update in progress", Kind::Binary},
        {"programming", "Programming target", Kind::Sensor},
        {"group1_enabled", "Group 1 enabled", Kind::Binary},
        {"group1_dispensing", "Group 1 dispensing", Kind::Binary},
        {"group1_no_flow", "Group 1 no flow", Kind::Problem},
        {"group1_taring", "Group 1 taring", Kind::Binary},
        {"group1_scale_phase", "Group 1 scale phase", Kind::Sensor},
        {"group1_button", "Group 1 button", Kind::Sensor},
        {"group1_cycle", "Group 1 backflush cycle", Kind::Sensor},
        {"group1_pulses", "Group 1 pulses", Kind::Sensor},
        {"group1_target", "Group 1 target pulses", Kind::Sensor},
        {"group2_enabled", "Group 2 enabled", Kind::Binary},
        {"group2_dispensing", "Group 2 dispensing", Kind::Binary},
        {"group2_no_flow", "Group 2 no flow", Kind::Problem},
        {"group2_taring", "Group 2 taring", Kind::Binary},
        {"group2_scale_phase", "Group 2 scale phase", Kind::Sensor},
        {"group2_button", "Group 2 button", Kind::Sensor},
        {"group2_cycle", "Group 2 backflush cycle", Kind::Sensor},
        {"group2_pulses", "Group 2 pulses", Kind::Sensor},
        {"group2_target", "Group 2 target pulses", Kind::Sensor},
        {"scale_link", "Scale connection", Kind::Sensor},
        {weightKeys[0], "Left single target", Kind::Target},
        {weightKeys[1], "Left double target", Kind::Target},
        {weightKeys[2], "Right single target", Kind::Target},
        {weightKeys[3], "Right double target", Kind::Target},
        {"scale_weight", "Scale weight", Kind::Weight},
        {pulseKeys[0], "Left single dose", Kind::Dose},
        {pulseKeys[1], "Left double dose", Kind::Dose},
        {pulseKeys[2], "Right single dose", Kind::Dose},
        {pulseKeys[3], "Right double dose", Kind::Dose},
        {"shots", "Shots recorded", Kind::Sensor},
        {"last_shot_group", "Last shot group", Kind::Sensor},
        {"last_shot_button", "Last shot button", Kind::Sensor},
        {"last_shot_duration", "Last shot duration", Kind::Duration},
        {"last_shot_pulses", "Last shot pulses", Kind::Pulses},
        {"last_shot_weight", "Last shot weight", Kind::Weight},
        {"uptime", "Uptime", Kind::Uptime},
        {"last_boot", "Last boot", Kind::Timestamp},
    };

    const std::string base = std::string("brewpilot/") + device;
    std::string topic;
    topic.reserve(100);
    topic = std::string("homeassistant/number/") + device + "/backflush_cycles/config";
    if (!publish(topic.c_str(), ""))
        return false;
    // Replace the old unconfirmed selector without changing the device or any other entity ID.
    // Flow meter calibration is gone too.
    static constexpr const char *retired[][2] = {
        {"select", "scale_mode"}, {"sensor", "scale_mode"},
        {"sensor", "group1_calibration"}, {"sensor", "group2_calibration"},
        {"button", "calibrate_group1"}, {"button", "calibrate_group2"},
        {"sensor", "calibration_status"}, {"sensor", "calibration_group"},
        // Renamed.
        {"binary_sensor", "group1_extracting"},
        {"sensor", "usage_group1_extractions"}, {"button", "reset_usage_group1_extractions"},
        {"binary_sensor", "tea"}, {"number", "tea_ms"},
        {"sensor", "usage_tea"}, {"button", "reset_usage_tea"},
        {"text", "scale_assignment"},
    };
    for (const auto &[kind, key] : retired)
    {
        topic = "homeassistant/";
        topic.append(kind).append("/").append(device).append("/").append(key).append("/config");
        if (!publish(topic.c_str(), ""))
            return false;
    }
    for (const auto &entity : entities)
    {
        if constexpr (!GROUP_TWO_ACTIVE)
            if (std::string_view(entity.key).substr(0, 7) == "group2_")
                continue;
        topic = "homeassistant/";
        topic.append(component(entity.kind)).append("/").append(device).append("/").append(entity.key).append("/config");
        // Firmware 0.1 announced targets as sensors; an empty retained config removes those.
        if (entity.kind == Kind::Target)
        {
            const std::string sensor = std::string("homeassistant/sensor/") + device + "/" + entity.key + "/config";
            if (!publish(sensor.c_str(), ""))
                return false;
        }

        auto json = configJson(device, displayName, entity.name, entity.key, "state");
        entityProperties(json, entity.kind, base, entity.key);
        if (json.size() >= 1400 || !publish(topic.c_str(), json.c_str()))
            return false;
    }
    return discoverDetails(device, displayName, publish, ticket, revision);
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
inline network::Command command(std::string_view key, const char *data, size_t length)
{
    using Kind = network::Command::Kind;
    const std::string_view value(data, length);
    for (uint8_t i = 0; i < 4; ++i)
    {
        if (key == weightKeys[i])
        {
            const auto tenths = number(value, minDoseWeightTenths, maxDoseWeightTenths, true);
            return tenths ? network::Command{Kind::Target, i, *tenths} : network::Command{};
        }
        if (key == pulseKeys[i])
        {
            const auto pulses = number(value, 1, UINT32_MAX);
            return pulses ? network::Command{Kind::Dose, i, *pulses} : network::Command{};
        }
    }
    return detailsCommand(key, value);
}

struct StateWriter
{
    std::string &json;
    const DoseNames &names;

    std::string &field(const char *key)
    {
        if (json.size() > 1)
            json += ',';
        return json.append("\"").append(key).append("\":");
    }

    void binary(const char *key, bool on) { field(key) += on ? "\"ON\"" : "\"OFF\""; }

    void timestamp(const char *key, time_t when)
    {
        auto &value = field(key);
        if (!when)
        {
            value += "null";
            return;
        }
        std::tm utc{};
        char text[96]{};
        gmtime_r(&when, &utc);
        std::snprintf(text, sizeof(text), "\"%04d-%02d-%02dT%02d:%02d:%02d+00:00\"",
                      utc.tm_year + 1900, utc.tm_mon + 1, utc.tm_mday, utc.tm_hour, utc.tm_min, utc.tm_sec);
        value += text;
    }

    template <typename Labels>
    void label(const char *key, const Labels &labels, unsigned index)
    {
        field(key).append("\"").append(index < std::size(labels) ? labels[index] : "Unknown").append("\"");
    }

    void grams(const char *key, int32_t tenths)
    {
        appendGrams(field(key), tenths);
    }

    void writeGroup(const telemetry::Group &group, uint8_t flags, unsigned i, scale::Phase phase)
    {
        static constexpr const char *phases[]{"Idle", "Taring", "Running", "Settling"};
        static constexpr const char *keys[][8]{
            {"group1_enabled", "group1_dispensing", "group1_taring", "group1_button", "group1_cycle", "group1_pulses", "group1_target", "group1_scale_phase"},
            {"group2_enabled", "group2_dispensing", "group2_taring", "group2_button", "group2_cycle", "group2_pulses", "group2_target", "group2_scale_phase"},
        };
        const auto &key = keys[i];
        const bool enabled = flags & (32 << i);
        const bool dispensing = flags & (8 << i);
        binary(key[0], enabled);
        binary(key[1], dispensing);
        binary(key[2], phase == scale::Phase::Taring);
        label(key[7], phases, uint8_t(phase));
        json::quote(field(key[3]), doseLabel(names, group.button));
        field(key[4]) += std::to_string(group.cycle);
        field(key[5]) += std::to_string(group.current);
        field(key[6]) += std::to_string(group.target);
        }

    void writeScale(DoseMode mode, const DoseValues &values, const scale::Activity &activity)
    {
        static constexpr const char *modes[] = {"Volumetric", "Brew by weight", "Timed"};
        label("scale_mode", modes, uint8_t(mode));
        auto group = activity.groups.begin();
        // Keep the existing scalar scale sensor; phases above remain group-specific.
        if constexpr (GROUP_TWO_ACTIVE)
        {
            const auto &secondary = activity.groups.back();
            if (group->phase == scale::Phase::Idle && (secondary.phase != scale::Phase::Idle ||
                (group->link != scale::Link::Ready && secondary.link == scale::Link::Ready)))
                group = &secondary;
        }
        label("scale_link", scaleLinks, uint8_t(group->link));
        for (unsigned i = 0; i < std::size(weightKeys); ++i)
        {
            // Home Assistant rejects numbers below the announced minimum and keeps the old value; null clears it.
            if (mode == DoseMode::BrewByWeight && values[i])
                grams(weightKeys[i], values[i]);
            else
                field(weightKeys[i]) += "null";
        }
        if (group->link == scale::Link::Ready && group->tenths != INT32_MIN)
            grams("scale_weight", group->tenths);
        else
            field("scale_weight") += "null";
    }

    void writeDoses(DoseMode mode, const DoseValues &values)
    {
        for (unsigned i = 0; i < std::size(pulseKeys); ++i)
            field(pulseKeys[i]) += mode == DoseMode::Volumetric && values[i] ? std::to_string(values[i]) : "null";
    }

    void writeShots(const shots::Record &shot)
    {
        field("shots") += std::to_string(shot.seq);
        if (!shot.seq)
        {
            for (auto key : {"last_shot_group", "last_shot_button", "last_shot_duration", "last_shot_pulses", "last_shot_weight"})
                field(key) += "null";
            return;
        }
        field("last_shot_group") += std::to_string(shot.group);
        json::quote(field("last_shot_button"), doseLabel(names, shot.button));
        field("last_shot_duration");
        json.append(std::to_string(shot.durationTenths / 10)).append(".").append(1, char('0' + shot.durationTenths % 10));
        field("last_shot_pulses") += std::to_string(shot.pulses);
        if (shot.weight == shots::unknownWeight)
            field("last_shot_weight") += "null";
        else
            grams("last_shot_weight", shot.weight);
    }
};

inline time_t bootTime(int64_t nowUs, int64_t uptimeUs)
{
    return nowUs > 1700000000LL * 1000000 ? time_t((nowUs - uptimeUs + 500000) / 1000000) : 0;
}

inline std::string state(const telemetry::Snapshot &machine, DoseMode mode, const DoseValues &values,
                         const scale::Activity &activity, const shots::Record &shot, uint32_t uptime,
                         const DoseNames &names = {}, time_t boot = 0)
{
    static constexpr const char *programming[] = {"Off", "Group 1", "Group 2", "Hot water"};
    std::string json;
    json.reserve(768);
    json = '{';
    StateWriter writer{json, names};
    writer.binary("filling", machine.flags & 1);
    writer.binary("boiler_fill_warning", machine.boilerFillWarning);
    writer.binary("group1_no_flow", machine.one.noFlow);
    if constexpr (GROUP_TWO_ACTIVE)
        writer.binary("group2_no_flow", machine.two.noFlow);
    writer.binary("pump", machine.flags & 2);
    writer.binary("hot_water", machine.flags & 4);
    writer.binary("meters", machine.flags & 128);
    writer.binary("updating", machine.updatingFirmware);
    writer.label("programming", programming, machine.programming);
    writer.writeGroup(machine.one, machine.flags, 0, activity.groups[0].phase);
    if constexpr (GROUP_TWO_ACTIVE)
        writer.writeGroup(machine.two, machine.flags, 1, activity.groups[1].phase);
    writer.writeScale(mode, values, activity);
    writer.writeDoses(mode, values);
    writer.writeShots(shot);
    writer.field("uptime") += std::to_string(uptime / 60 * 60);
    writer.timestamp("last_boot", boot);
    json += '}';
    return json;
}
} // namespace homeAssistant
