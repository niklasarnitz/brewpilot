#include "Maintenance.h"
#include "ble/Shots.h"
#include "config/BuildIdentity.h"
#include "config/SelectedMachine.h"
#include <algorithm>
#include <charconv>
#include <cstdio>

namespace homeAssistant
{
namespace
{
using Kind = network::Command::Kind;
struct Label { const char *key; const char *name; };
constexpr Label groupCounters[] = {
    {"left_single", "Left single"}, {"left_double", "Left double"},
    {"right_single", "Right single"}, {"right_double", "Right double"},
    {"continuous", "Continuous"}, {"extractions", "Extractions"}, {"interrupted", "Interrupted extractions"},
    {"backflushes", "Completed backflushes"}, {"valve_ms", "Valve open time"}, {"pulses", "Flow pulses"},
};
constexpr Label machineCounters[] = {
    {"tea", "Hot water pours"}, {"fills", "Boiler fills"}, {"fill_ms", "Boiler fill time"},
    {"pump_ms", "Pump time"}, {"uptime_ms", "Operating time"},
};
static_assert(std::size(groupCounters) == size_t(usage::Group::Count));
static_assert(std::size(machineCounters) == size_t(usage::Machine::Count));

struct Range { Label label; uint32_t min, max; const char *unit; };
constexpr Range cleaningControls[] = {
    {{"cleaning_pump_ms", "Backflush pump time"}, 1, UINT32_MAX, "ms"},
    {{"cleaning_pause_ms", "Backflush pause time"}, 0, UINT32_MAX, "ms"},
    {{"cleaning_cycles", "Backflush cycle count"}, 1, UINT8_MAX, "cycles"},
    {{"cleaning_reminder_every", "Cleaning reminder interval (0 disables)"}, 0, UINT32_MAX, "pours"},
};
constexpr Label healthFields[] = {
    {"boot", "Diagnostic boot number"}, {"free_heap", "Free heap"}, {"min_heap", "Minimum free heap"},
    {"reset_reason", "Reset reason"}, {"loop_us", "Loop work time"}, {"max_loop_us", "Peak loop work time"},
    {"wifi_rssi", "Wi-Fi signal"}, {"nvs_used", "NVS entries used"}, {"nvs_free", "NVS entries free"},
    {"nvs_total", "NVS entries total"}, {"probe_status", "Boiler probe status"}, {"probe_raw", "Boiler probe raw"},
};
constexpr const char *diagnosticCodes[] = {
    "SettingsUnreadable", "SettingsWrite", "HistoryUnreadable", "HistoryWrite", "JournalUnreadable", "JournalWrite",
    "AbnormalReset", "WatchdogUnavailable", "FlowSetup", "ProbeRead", "BoilerFill", "NoFlow", "ScaleUnavailable",
    "ScaleAborted", "ScaleSessionFailed", "ScaleHandoffTimeout", "ScaleReadingLost", "ScaleCupRemoved",
};
static_assert(std::size(diagnosticCodes) == unsigned(diagnostics::Code::Count));

std::string join(std::initializer_list<std::string_view> parts)
{
    std::string joined;
    for (const auto part : parts)
        joined.append(part);
    return joined;
}

template <typename Integer>
std::string &appendNumber(std::string &value, Integer n)
{
    char digits[21]; // Enough for the widest signed or unsigned telemetry counter.
    const auto end = std::to_chars(std::begin(digits), std::end(digits), n).ptr;
    return value.append(digits, size_t(end - digits));
}

std::string groupKey(unsigned group) { return std::string("group").append(1, char('0' + group)); }
std::string groupName(unsigned group) { return std::string("Group ").append(1, char('0' + group)); }
constexpr std::string_view press = "PRESS";
constexpr Label modeActions[] = {{"confirm_mode_volumetric", "Confirm Volumetric (clears all targets)"},
                                 {"confirm_mode_weight", "Confirm Brew by Weight (clears all targets)"},
                                 {"confirm_mode_timed", "Confirm Timed (clears all targets)"}};
static_assert(unsigned(DoseMode::Volumetric) == 0 && unsigned(DoseMode::BrewByWeight) == 1 && unsigned(DoseMode::Timed) == 2);
constexpr auto diagnostic = R"(,"entity_category":"diagnostic","enabled_by_default":false)";
constexpr auto problem = R"(,"device_class":"problem")";
} // namespace

std::string &quote(std::string &json, std::string_view value)
{
    json += '"';
    constexpr char hex[] = "0123456789abcdef";
    for (unsigned char c : value)
    {
        if (c == '"' || c == '\\')
            json += '\\';
        if (c < 32)
        {
            json += "\\u00";
            json += hex[c >> 4];
            json += hex[c & 15];
        }
        else
            json += char(c);
    }
    return json += '"';
}

std::string_view doseLabel(const DoseNames &names, unsigned button)
{
    constexpr const char *otherButtons[] = {"Continuous", "Continuous held", "Backflush", "None"};
    if (button >= names.size())
    {
        const auto offset = button - names.size();
        return offset < std::size(otherButtons) ? otherButtons[offset] : "Unknown";
    }
    const auto &name = names[button];
    const auto length = size_t(std::find(name.begin(), name.end(), '\0') - name.begin());
    return length ? std::string_view(name.data(), length) : groupCounters[button].name;
}

namespace
{
network::Command assignScale(std::string_view value, uint8_t slot)
{
    // Example: 06:05:04:03:02:01/1/1 (address/type/driver).
    if (value.size() != 21 || value[17] != '/' || value[19] != '/')
        return {};
    scale::Identity identity{{}, uint8_t(value[18] - '0'), scale::Driver(uint8_t(value[20] - '0'))};
    for (size_t i = 0; i < identity.address.size(); ++i)
    {
        const auto pair = value.substr(3 * i, 2);
        auto &byte = identity.address[identity.address.size() - 1 - i];
        if (std::from_chars(pair.data(), pair.data() + 2, byte, 16).ptr != pair.data() + 2 ||
            (i != identity.address.size() - 1 && value[i * 3 + 2] != ':'))
            return {};
    }
    if (!scale::validIdentity(identity))
        return {};
    network::Command result{Kind::AssignScale, slot, 1};
    std::copy(identity.address.begin(), identity.address.end(), result.text.begin());
    result.text[6] = char(identity.addressType);
    result.text[7] = char(identity.driver);
    return result;
}

struct Json
{
    std::string &out;
    std::string &key(std::string_view name)
    {
        if (out.back() != '{')
            out += ',';
        return quote(out, name) += ':';
    }
    void number(std::string_view name, uint64_t value) { appendNumber(key(name), value); }
    void available(std::string_view name, bool known, int64_t value)
    {
        auto &field = key(name);
        if (known)
            appendNumber(field, value);
        else
            field += "null";
    }
    void text(std::string_view name, std::string_view value) { quote(key(name), value); }
    void binary(std::string_view name, bool value) { text(name, value ? "ON" : "OFF"); }
};

void stamp(std::string &json, const diagnostics::Stamp &at)
{
    json += '{';
    Json fields{json};
    fields.number("boot", at.boot);
    fields.number("uptime_s", at.uptimeSeconds);
    fields.available("unix_s", at.unixSeconds != 0, at.unixSeconds);
    json += '}';
}

void history(Json &fields, const diagnostics::Log &log)
{
    fields.number("diagnostic_events", log.size);
    auto &json = fields.key("diagnostic_history");
    json += "{\"events\":[";
    for (unsigned i = 0; i < log.size; ++i)
    {
        if (i)
            json += ',';
        const auto &entry = log.events[i];
        json += '{';
        const auto code = unsigned(entry.code);
        fields.text("code", code < std::size(diagnosticCodes) ? diagnosticCodes[code] : "Unknown");
        fields.text("severity", entry.severity == diagnostics::Severity::Error ? "error" : "warning");
        fields.number("source", unsigned(entry.source));
        fields.number("context", entry.context);
        fields.available("measurement", true, entry.measurement);
        const auto end = std::find(std::begin(entry.firmware), std::end(entry.firmware), '\0');
        fields.text("firmware", {entry.firmware, size_t(end - entry.firmware)});
        stamp(fields.key("at"), entry.at);
        json += '}';
    }
    json += "],\"totals\":{";
    for (unsigned i = 0; i < std::size(diagnosticCodes); ++i)
    {
        const auto &total = log.totals[i];
        if (!total.count)
            continue;
        fields.key(diagnosticCodes[i]) += '{';
        fields.number("count", total.count);
        stamp(fields.key("first"), total.first);
        stamp(fields.key("last"), total.last);
        json += '}';
    }
    json += "}}";
}
} // namespace


// MQTT numbers are whole unsigned values, or weights with one fractional digit.
std::optional<uint32_t> number(std::string_view value, uint32_t low, uint32_t high, bool tenths)
{
    const auto end = value.find_first_not_of("0123456789");
    const auto whole = value.substr(0, end);
    const auto rest = value.substr(whole.size());
    if (whole.empty() || whole.size() > 10 || (whole.size() > 1 && whole.front() == '0'))
        return {};
    uint64_t result = 0;
    for (char digit : whole)
        result = result * 10 + (digit - '0');
    if (tenths)
        result *= 10;
    if (!rest.empty())
    {
        if (!tenths || rest.size() != 2 || rest[0] != '.' || rest[1] < '0' || rest[1] > '9')
            return {};
        result += rest[1] - '0';
    }
    if (result < low || result > high)
        return {};
    return uint32_t(result);
}

std::string configJson(std::string_view id, std::string_view displayName, std::string_view name, std::string_view key,
                       std::string_view stateTopic)
{
    std::string json = R"({"name":)";
    json.reserve(560);
    quote(json, name).append(R"(,"unique_id":")").append(id).append("_").append(key);
    json.append(R"(","availability_topic":"brewpilot/)").append(id).append("/availability\"");
    json.append(R"(,"device":{"identifiers":[")").append(id).append(R"("],"name":)");
    quote(json, displayName);
    json += R"(,"manufacturer":"BrewPilot","model":)";
    quote(json, build::machine).append(R"(,"sw_version":)");
    quote(json, BREWPILOT_FIRMWARE_VERSION).append(R"(,"hw_version":)");
    quote(json, BREWPILOT_PCB_REV).append("}");
    if (!stateTopic.empty())
    {
        json.append(R"(,"state_topic":"brewpilot/)").append(id).append("/").append(stateTopic);
        json.append(R"(","value_template":"{{ value_json.)").append(key).append(" }}\"");
    }
    return json;
}

bool discoverMaintenance(std::string_view id, std::string_view displayName, const PublishConfig &publish,
                         std::string_view ticket, uint32_t revision, Discovery scope)
{
    const auto config = [&](std::string_view component, const std::string &key, std::string_view name,
                            std::string_view properties, bool command = false, bool state = true, bool action = false) {
        if (scope == Discovery::Ticket && !action)
            return true;
        const auto topic = join({"homeassistant/", component, "/", id, "/", key, "/config"});
        auto json = configJson(id, displayName, name, key, state ? "maintenance" : "");
        if (command)
            json.append(R"(,"retain":false,"command_topic":"brewpilot/)").append(id).append("/").append(key).append("/set\"");
        json.append(properties) += '}';
        return publish(topic.c_str(), json.c_str());
    };
    const auto action = [&](const std::string &key, std::string_view name, std::string_view payload = press) {
        const auto props = join({R"(,"payload_press":")", ticket, ":", payload,
                                 R"(","entity_category":"config","enabled_by_default":false)"});
        return config("button", key, name, props, true, false, true);
    };
    const auto setting = [&](const Range &r) {
        std::string props = R"(,"entity_category":"config","mode":"box","step":1,"min":)";
        appendNumber(props, r.min) += R"(,"max":)";
        appendNumber(props, r.max).append(R"(,"unit_of_measurement":")").append(r.unit);
        props += R"(","command_template":"{{ value | int }}")";
        return config("number", r.label.key, r.label.name, props, true);
    };
    std::string revisionText;
    appendNumber(revisionText, revision);
    for (const auto &mode : modeActions)
        if (!action(mode.key, mode.name, revisionText))
            return false;
    for (size_t i = 0; i < 4; ++i)
        if (!action(join({"clear_target_", groupCounters[i].key}),
                    join({"Clear active ", groupCounters[i].name, " target"}), revisionText))
            return false;
    if (scope == Discovery::Revision)
        return true;
    for (const auto &r : cleaningControls)
        if (!setting(r))
            return false;
    if (!setting({{"tea_ms", "Hot water duration"}, 1, UINT32_MAX, "ms"}))
        return false;
    for (const auto &counter : machineCounters)
    {
        const auto key = join({"usage_", counter.key});
        if (!config("sensor", key, counter.name, "") || !action(join({"reset_", key}), join({"Reset ", counter.name})))
            return false;
    }
    for (unsigned group = firstGroup; group < firstGroup + groupCount; ++group)
    {
        const auto prefix = groupKey(group);
        const auto title = groupName(group);
        for (size_t i = 0; i < std::size(groupCounters); ++i)
        {
            const auto &counter = groupCounters[i];
            const auto key = join({"usage_", prefix, "_", counter.key});
            const auto name = join({title, " ", counter.name});
            std::string attributes;
            if (i < 4)
                attributes = join({R"(,"json_attributes_topic":"brewpilot/)", id,
                                  R"(/maintenance","json_attributes_template":"{{ {'dose_name': value_json.name_)", counter.key,
                                  R"(} | to_json }}")"});
            if (!config("sensor", key, name, attributes) || !action(join({"reset_", key}), join({"Reset ", name})))
                return false;
        }
        if (!config("sensor", join({prefix, "_since_cleaning"}), join({title, " qualifying pours since cleaning"}), "") ||
            !config("binary_sensor", join({prefix, "_cleaning_due"}), join({title, " cleaning due"}), problem) ||
            !action(join({"reset_", prefix, "_cleaning"}), join({"Reset ", title, " cleaning count"})) ||
            !action(join({"reset_usage_", prefix}), join({"Reset ", title, " usage"})) ||
            !config("sensor", join({prefix, "_flow_total"}), join({title, " flowmeter pulses since boot"}), diagnostic) ||
            !config("sensor", join({prefix, "_flow_edge_ms"}), join({title, " last flowmeter edge (ms since boot)"}), diagnostic) ||
            !config("sensor", join({prefix, "_scale_link"}), join({title, " scale connection"}), "") ||
            !config("sensor", join({prefix, "_scale_weight"}), join({title, " scale weight"}),
                    R"(,"device_class":"weight","unit_of_measurement":"g")") ||
            (FLOWMETERS_ACTIVE && !config("button", join({"calibrate_", prefix}), join({"Arm ", title, " calibration"}),
                    R"(,"payload_press":"PRESS","entity_category":"config")", true, false)))
            return false;
    }
    for (size_t i = 0; i < 4; ++i)
    {
        const auto &dose = groupCounters[i];
        if (!config("text", join({"name_", dose.key}), join({dose.name, " name"}),
                    R"(,"entity_category":"config","min":0,"max":32)", true))
            return false;
        const auto key = join({"timed_", dose.key});
        const auto name = join({dose.name, " timed target"});
        if (!setting({{key.c_str(), name.c_str()}, 1, UINT32_MAX, "ms"}))
            return false;
    }
    for (const auto &field : healthFields)
        if (!config("sensor", field.key, field.name, diagnostic))
            return false;
    if constexpr (groupCount == 2)
        if (!config("text", "secondary_scale_assignment", "Group 2 scale (empty shares primary)",
                    R"(,"entity_category":"config","min":0,"max":21)", true))
            return false;
    return config("binary_sensor", "cleaning_unreliable", "Usage and cleaning counts unreliable", problem) &&
           config("binary_sensor", "cleaning_settings_unreliable", "Cleaning settings unreliable", problem) &&
           config("binary_sensor", "cleaning_concurrent", "Brewing during backflush", problem) &&
           config("sensor", "dose_mode", "Active dose mode", "") &&
           config("text", "machine_name", "Machine display name (empty restores factory name)",
                  R"(,"entity_category":"config","min":0,"max":32)", true) &&
           config("text", "scale_assignment", "Assigned scale (address/type/driver)",
                  R"(,"entity_category":"config","max":21)", true) &&
           config("sensor", "calibration_status", "Calibration status", "") &&
           config("sensor", "calibration_group", "Calibration group", "") &&
           config("sensor", "program_status", "Program by Weight status", "") &&
           config("button", "cancel_arm", "Cancel armed program or calibration",
                  R"(,"payload_press":"PRESS","entity_category":"config")", true, false) &&
           config("number", "program_weight", "Arm Program by Weight",
                  R"(,"min":1,"max":100,"step":0.1,"mode":"box","unit_of_measurement":"g")", true, false) &&
           [&] {
               if (scope != Discovery::Full)
                   return true;
               auto json = configJson(id, displayName, "Diagnostic history", "diagnostic_events", "diagnostics");
               json.append(diagnostic).append(R"(,"json_attributes_topic":"brewpilot/)").append(id)
                   .append(R"(/diagnostics","json_attributes_template":"{{ value_json.diagnostic_history | to_json }}"})");
               const auto topic = join({"homeassistant/sensor/", id, "/diagnostic_events/config"});
               return publish(topic.c_str(), json.c_str());
           }() &&
           action("reset_usage", "Reset all usage") && action("clear_diagnostics", "Clear diagnostic history");
}

network::Command maintenanceCommand(std::string_view key, std::string_view value)
{
    for (uint8_t i = 0; i < std::size(modeActions); ++i)
        if (key == modeActions[i].key)
        {
            const auto revision = number(value, 0, UINT32_MAX);
            return revision ? network::Command{Kind::ConfirmMode, i, *revision} : network::Command{};
        }
    if (key == "machine_name")
    {
        network::Command result{Kind::MachineName};
        if (!DoseSettings::validName(value))
            return {};
        std::copy(value.begin(), value.end(), result.text.begin());
        return result;
    }
    if (key == "scale_assignment")
        return assignScale(value, 0);
    if (key == "tea_ms")
    {
        const auto duration = number(value, 1, UINT32_MAX);
        return duration ? network::Command{Kind::TeaTime, 0, *duration} : network::Command{};
    }
    if constexpr (groupCount == 2)
        if (key == "secondary_scale_assignment")
            return value.empty() ? network::Command{Kind::AssignScale, 1} : assignScale(value, 1);
    for (uint8_t i = 0; i < std::size(cleaningControls); ++i)
    {
        const auto &r = cleaningControls[i];
        if (key == r.label.key)
        {
            const auto parsed = number(value, r.min, r.max);
            return parsed ? network::Command{Kind::Cleaning, i, *parsed} : network::Command{};
        }
    }
    for (uint8_t i = 0; i < 4; ++i)
    {
        const auto suffix = groupCounters[i].key;
        if (key == join({"name_", suffix}))
        {
            network::Command result{Kind::DoseName, i};
            static_assert(result.text.size() == DoseNames::value_type{}.size());
            if (!DoseSettings::validName(value))
                return {};
            std::copy(value.begin(), value.end(), result.text.begin());
            return result;
        }
        if (key == join({"timed_", suffix}))
        {
            const auto parsed = number(value, 1, UINT32_MAX);
            return parsed ? network::Command{Kind::TimedDose, i, *parsed} : network::Command{};
        }
        if (key == join({"clear_target_", suffix}))
        {
            const auto revision = number(value, 0, UINT32_MAX);
            return revision ? network::Command{Kind::ClearTarget, i, *revision} : network::Command{};
        }
    }
    if (key == "program_weight")
    {
        const auto weight = number(value, minDoseWeightTenths, maxDoseWeightTenths, true);
        return weight ? network::Command{Kind::ProgramWeight, 0, *weight} : network::Command{};
    }
    if (value != press)
        return {};
    if (key == "cancel_arm")
        return {Kind::CancelArm};
    if (key == "clear_diagnostics")
        return {Kind::ClearDiagnostics};
    if (key == "reset_usage")
        return {Kind::ResetAll};
    for (uint8_t i = 0; i < std::size(machineCounters); ++i)
        if (key == join({"reset_usage_", machineCounters[i].key}))
            return {Kind::ResetMachineCounter, i};
    for (uint8_t group = firstGroup; group < firstGroup + groupCount; ++group)
    {
        const auto prefix = groupKey(group);
        if (FLOWMETERS_ACTIVE && key == join({"calibrate_", prefix}))
            return {Kind::Calibrate, group};
        if (key == join({"reset_", prefix, "_cleaning"}))
            return {Kind::ResetCleaning, group};
        const auto usage = join({"reset_usage_", prefix});
        if (key == usage)
            return {Kind::ResetGroup, group};
        for (uint8_t i = 0; i < std::size(groupCounters); ++i)
            if (key == join({usage, "_", groupCounters[i].key}))
                return {Kind::ResetGroupCounter, group, i};
    }
    return {};
}

void appendGrams(std::string &json, int32_t tenths)
{
    const auto magnitude = tenths < 0 ? 0u - uint32_t(tenths) : uint32_t(tenths);
    if (tenths < 0)
        json += '-';
    appendNumber(json, magnitude / 10) += '.';
    json += char('0' + magnitude % 10);
}

void maintenanceState(const Maintenance &snapshot, std::string &json, std::string_view displayName)
{
    json = '{';
    Json fields{json};
    fields.text("machine_name", displayName);
    fields.available("tea_ms", snapshot.teaMs != 0, snapshot.teaMs);
    const bool cleaningReady = snapshot.cleaningStorage == cleaning::Storage::Ready;
    for (size_t i = 0; i < std::size(cleaningControls); ++i)
        fields.available(cleaningControls[i].label.key, cleaningReady, snapshot.settings.*cleaning::fields[i]);
    fields.binary("cleaning_settings_unreliable", !cleaningReady);
    for (size_t i = 0; i < std::size(machineCounters); ++i)
    {
        const auto value = snapshot.usage.machine[i];
        fields.number(join({"usage_", machineCounters[i].key}), i == size_t(usage::Machine::UptimeMs) ? value / 60000 * 60000 : value);
    }
    for (unsigned group = firstGroup; group < firstGroup + groupCount; ++group)
    {
        const auto prefix = groupKey(group);
        const auto &flow = snapshot.health.flow[group - 1];
        for (size_t i = 0; i < std::size(groupCounters); ++i)
            fields.number(join({"usage_", prefix, "_", groupCounters[i].key}), snapshot.usage.groups[group - 1][i]);
        fields.number(join({prefix, "_since_cleaning"}), snapshot.cleaning.sinceCleaning[group - 1]);
        fields.binary(join({prefix, "_cleaning_due"}), snapshot.cleaning.reminder[group - 1]);
        fields.number(join({prefix, "_flow_total"}), flow.count);
        fields.number(join({prefix, "_flow_edge_ms"}), flow.lastAt);
        const auto &reading = snapshot.groupScales[group - 1];
        fields.text(join({prefix, "_scale_link"}), scaleLinks[unsigned(reading.link)]);
        auto &weight = fields.key(join({prefix, "_scale_weight"}));
        if (reading.link == scale::Link::Ready && reading.tenths != shots::unknownWeight)
            appendGrams(weight, reading.tenths);
        else
            weight += "null";
    }
    fields.binary("cleaning_unreliable", !snapshot.cleaning.countsReliable);
    fields.binary("cleaning_concurrent", snapshot.cleaning.concurrentBrewing);
    constexpr const char *modes[]{"Volumetric", "Brew by weight", "Timed"};
    constexpr const char *program[]{"Idle", "Open", "Armed", "Running", "Saving", "Saved", "Failed"};
    constexpr const char *calibration[]{"Idle", "Armed", "Running", "Settling", "Saved", "Failed"};
    fields.text("dose_mode", modes[unsigned(snapshot.doses.mode)]);
    fields.text("program_status", program[unsigned(snapshot.program)]);
    fields.text("calibration_status", calibration[unsigned(snapshot.calibration)]);
    fields.available("calibration_group", snapshot.calibrationGroup != 0, snapshot.calibrationGroup);
    const auto assignment = [&](std::string_view key, const std::optional<scale::Identity> &scale, std::string_view unassigned) {
        if (!scale)
        {
            fields.text(key, unassigned);
            return;
        }
        const auto &a = scale->address;
        char identity[26];
        snprintf(identity, sizeof(identity), "%02X:%02X:%02X:%02X:%02X:%02X/%u/%u",
                 a[5], a[4], a[3], a[2], a[1], a[0], scale->addressType, unsigned(scale->driver));
        fields.text(key, identity);
    };
    assignment("scale_assignment", snapshot.scale, "Unassigned");
    if constexpr (groupCount == 2)
        assignment("secondary_scale_assignment", snapshot.secondaryScale, "");
    for (size_t i = 0; i < snapshot.doses.names.size(); ++i)
    {
        const auto &dose = groupCounters[i];
        fields.text(join({"name_", dose.key}), doseLabel(snapshot.doses.names, i));
        fields.available(join({"timed_", dose.key}), snapshot.doses.mode == DoseMode::Timed && snapshot.doses.targets[i],
                         snapshot.doses.targets[i]);
    }
    const auto &health = snapshot.health;
    fields.number("boot", health.boot);
    fields.number("free_heap", health.freeHeap);
    fields.number("min_heap", health.minimumHeap);
    fields.available("reset_reason", true, health.resetReason);
    fields.number("loop_us", health.loopWorkUs);
    fields.number("max_loop_us", health.maxLoopWorkUs);
    fields.available("wifi_rssi", health.wifiRssi != 0, health.wifiRssi);
    fields.available("nvs_used", health.storageStatsAvailable, health.nvsUsed);
    fields.available("nvs_free", health.storageStatsAvailable, health.nvsFree);
    fields.available("nvs_total", health.storageStatsAvailable, health.nvsTotal);
    fields.available("probe_status", health.probe.sampled, health.probe.status);
    fields.available("probe_raw", health.probe.sampled, health.probe.raw);
    json += '}';
}

void diagnosticState(const diagnostics::Log &log, std::string &json)
{
    json = '{';
    Json fields{json};
    history(fields, log);
    json += '}';
}
} // namespace homeAssistant
