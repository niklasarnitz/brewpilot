#include "network/HomeAssistantMachine.h"

#include "Log.h"
#include "network/HomeAssistantDetails.h"
#include "network/Network.h"
#include "protocol/Machine.h"
#include "state/StateHandler.h"
#include <algorithm>
#include <iterator>

namespace homeAssistant
{
namespace
{
using Kind = network::Command::Kind;
using protocol::Result;

const char *commandName(Kind kind)
{
    constexpr const char *names[]{
        "None", "Weight target", "Pulse target", "Cleaning setting", "Reset all usage", "Reset group usage",
        "Reset group counter", "Reset machine counter", "Reset cleaning count", "Clear diagnostics", "Dose name",
        "Timed target", "Program by weight", "Calibration", "Scale assignment", "Dose mode", "Machine name",
        "Hot water duration", "Clear target", "Cancel"};
    static_assert(std::size(names) == size_t(Kind::CancelArm) + 1);
    return size_t(kind) < std::size(names) ? names[size_t(kind)] : "Unknown command";
}

Result saved(bool success) { return success ? Result::Ok : Result::Storage; }

Result editCleaning(const network::Command &command, CleaningControl &control)
{
    cleaning::Settings values;
    values.*cleaning::fields[command.index] = command.value;
    return Result(control.edit(1u << command.index, values, false));
}

Result assignScale(const network::Command &command, ScaleControl &control, PreferenceHelper &store)
{
    scale::Identity primary{{}, uint8_t(command.text[6]), scale::Driver(command.text[7])};
    std::copy_n(command.text.begin(), primary.address.size(), primary.address.begin());
    auto secondary = control.secondaryIdentity();
    if constexpr (groupCount == 2)
    {
        if (command.index == 1)
        {
            secondary = command.value ? std::optional(primary) : std::nullopt;
            // The shared setter rejects an empty primary before touching either assignment.
            primary = control.scaleIdentity().value_or(scale::Identity{});
        }
    }
    return Result(control.setScaleAssignments(primary, secondary, false, store));
}

Result execute(const network::Command &command, MachineSettings &settings, StateHandler &state, PreferenceHelper &store,
               bool waterOperationBlocked, bool externalEditAllowed)
{
    auto &control = settings.scale;
    if (command.kind == Kind::CancelArm)
    {
        if (waterOperationBlocked)
            return Result::Busy;
        control.disarmCalibration(control.calibrationTarget());
        control.disarmTeaching();
        return Result::Ok;
    }
    if (!externalEditAllowed)
        return Result::Busy;
    auto &dose = settings.dose;
    auto &counters = state.usageCounters();
    const auto preset = Preset(command.index);
    switch (command.kind)
    {
    case Kind::Target:
        return Result(dose.setTarget(preset, DoseMode::BrewByWeight, command.value, false));
    case Kind::Dose:
        return Result(dose.setTarget(preset, DoseMode::Volumetric, command.value, false));
    case Kind::TimedDose:
        return Result(dose.setTarget(preset, DoseMode::Timed, command.value, false));
    case Kind::ClearTarget:
        return command.value == dose.editRevision() ? Result(dose.clearTarget(preset, false)) : Result::Stale;
    case Kind::ConfirmMode:
        return command.value == dose.editRevision() ? Result(dose.setMode(DoseMode(command.index), false)) : Result::Stale;
    case Kind::Cleaning:
        return editCleaning(command, settings.cleaning);
    case Kind::ResetAll:
        counters.resetAll();
        return Result::Ok;
    case Kind::ResetGroup:
        return saved(counters.resetGroup(command.index));
    case Kind::ResetGroupCounter:
        return saved(counters.reset(command.index, usage::Group(command.value)));
    case Kind::ResetMachineCounter:
        return saved(counters.reset(usage::Machine(command.index)));
    case Kind::ResetCleaning:
        return saved(counters.resetCleaning(command.index));
    case Kind::ClearDiagnostics:
        diagnostics::journal.clear();
        return Result::Ok;
    case Kind::DoseName:
    case Kind::MachineName:
    {
        const auto end = std::find(command.text.begin(), command.text.end(), '\0');
        const std::string_view name(command.text.data(), size_t(end - command.text.begin()));
        return command.kind == Kind::MachineName ? saved(network::setDisplayName(name))
                                                 : Result(dose.setName(preset, name, false));
    }
    case Kind::TeaTime:
        return Result(settings.tea.setDuration(command.value, false));
    case Kind::ProgramWeight:
        if (!dose.ready())
            return Result::Storage;
        if (dose.settings().mode == DoseMode::BrewByWeight)
            return Result::Invalid;
        // Both transitions enforce the same scale reservation; Armed also requires Open.
        dose.teach(scale::Program::Open, 0, false);
        return Result(dose.teach(scale::Program::Armed, uint16_t(command.value), false));
    case Kind::Calibrate:
        return Result(control.calibrate(true, command.index));
    case Kind::AssignScale:
        return assignScale(command, control, store);
    default:
        return Result::Invalid; // An unrecognized ingress command cannot become a preset write.
    }
}
} // namespace

void processCommand(MachineSettings &settings, StateHandler &state, PreferenceHelper &store,
                    bool waterOperationBlocked, bool externalEditAllowed)
{
    network::Command command;
    if (!network::takeCommand(command))
        return;
    const auto result = execute(command, settings, state, store, waterOperationBlocked, externalEditAllowed);
    // Home Assistant shows the unchanged value again; only the log can say why.
    constexpr const char *reasons[]{"", "machine busy", "storage error", "not possible now", "confirmation outdated"};
    if (result != Result::Ok)
        appLog("MQTT", "%s refused: %s", commandName(command.kind), reasons[unsigned(result)]);
}

void publishDetails(const MachineSettings &settings, StateHandler &state, const scale::Activity &activity)
{
    if (!network::detailsRequested())
        return;
    const auto &control = settings.scale;
    static Details details;
    details.settings = settings.cleaning.settings();
    details.cleaningStorage = settings.cleaning.storage();
    details.cleaning = state.cleaningStatus();
    details.usage = state.usageCounters().values();
    details.health = diagnostics::health(state);
    details.diagnostics = diagnostics::journal.entries();
    details.doses = settings.dose.settings();
    details.scale = control.scaleIdentity();
    details.program = activity.teaching;
    details.calibration = control.calibrationState();
    details.teaMs = settings.tea.duration();
    details.secondaryScale = control.secondaryIdentity();
    details.calibrationGroup = uint8_t(control.calibrationTarget());
    for (int group = 1; group <= int(groupCount); ++group)
    {
        const auto &reading = activity.groups[group - 1];
        details.groupScales[group - 1] = {reading.link, reading.tenths == INT32_MIN ? shots::unknownWeight : reading.tenths};
    }
    network::publishDetails(details);
}
}
