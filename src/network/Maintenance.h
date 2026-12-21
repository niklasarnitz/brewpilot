#pragma once

#include "Health.h"
#include "ble/Doses.h"
#include "network/Command.h"
#include "storage/CleaningSettings.h"
#include "storage/Diagnostics.h"
#include "storage/DoseSettings.h"
#include "storage/UsageCounters.h"
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace homeAssistant
{
struct Maintenance
{
    cleaning::Settings settings;
    cleaning::Status cleaning;
    usage::Totals usage;
    diagnostics::Health health;
    diagnostics::Log diagnostics;
    DoseSettings doses;
    std::optional<scale::Identity> scale;
    scale::Program program;
    doses::Calibration calibration;
};

using PublishConfig = std::function<bool(const char *, const char *)>;
std::string &quote(std::string &json, std::string_view value);
std::string_view doseLabel(const DoseNames &names, unsigned button);
std::string configJson(std::string_view id, std::string_view displayName, std::string_view name, std::string_view key,
                       std::string_view stateTopic);
bool discoverMaintenance(std::string_view id, std::string_view displayName, const PublishConfig &publish,
                         std::string_view ticket, uint32_t revision);
void maintenanceState(const Maintenance &snapshot, std::string &json, std::string_view displayName = {});
network::Command maintenanceCommand(std::string_view key, std::string_view value);
std::optional<uint32_t> number(std::string_view value, uint32_t low, uint32_t high, bool tenths = false);
extern uint32_t cleaning::Settings::*const cleaningFields[4];
} // namespace homeAssistant
