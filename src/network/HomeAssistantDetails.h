#pragma once

#include "Health.h"
#include "domain/Doses.h"
#include "domain/RecordState.h"
#include "domain/Scale.h"
#include "domain/Usage.h"
#include "network/Command.h"
#include "storage/CleaningSettings.h"
#include "storage/Diagnostics.h"
#include "storage/DoseSettings.h"
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace homeAssistant
{
struct Details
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
    struct ScaleReading { scale::Link link; int32_t tenths; };
    std::array<ScaleReading, 2> groupScales{};
    std::optional<scale::Identity> secondaryScale{};
    uint8_t calibrationGroup = 0;
    uint32_t teaMs = 0;
    RecordState cleaningStorage = RecordState::Ready;
};

using PublishConfig = std::function<bool(const char *, const char *)>;
void appendGrams(std::string &json, int32_t tenths);
inline constexpr const char *scaleLinks[]{"Off", "Searching", "Connecting", "Connected", "Signal lost"};
std::string_view doseLabel(const DoseNames &names, unsigned button);
std::string configJson(std::string_view id, std::string_view displayName, std::string_view name, std::string_view key,
                       std::string_view stateTopic);
enum class Discovery { Full, Ticket, Revision };
bool discoverDetails(std::string_view id, std::string_view displayName, const PublishConfig &publish,
                         std::string_view ticket, uint32_t revision, Discovery scope = Discovery::Full);
void detailsState(const Details &snapshot, std::string &json, std::string_view displayName = {});
using JsonSink = std::function<void(std::string_view)>;
// Writes the JSON in order, one event or total at a time, so a full journal needs no growing string.
void diagnosticState(const diagnostics::Log &log, const JsonSink &write);
network::Command detailsCommand(std::string_view key, std::string_view value);
std::optional<uint32_t> number(std::string_view value, uint32_t low, uint32_t high, bool tenths = false);
} // namespace homeAssistant
