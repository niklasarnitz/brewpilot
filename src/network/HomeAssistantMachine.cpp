#include "network/HomeAssistantMachine.h"

#include "network/Maintenance.h"
#include "network/Network.h"
#include "state/StateHandler.h"
#include <algorithm>

namespace homeAssistant
{
void processCommand(VolumetricsHelper &settings, StateHandler &state, PreferenceHelper &store,
                    bool waterOperationBlocked, bool externalEditAllowed)
{
    network::Command command;
    if (!network::takeCommand(command))
        return;
    using Kind = network::Command::Kind;
    auto &control = settings.scale;
    if (command.kind == Kind::CancelArm)
    {
        if (!waterOperationBlocked)
        {
            control.disarmCalibration(control.calibrationTarget());
            control.disarmTeaching();
        }
        return;
    }
    if (!externalEditAllowed)
        return;
    auto &dose = settings.dose;
    const auto preset = Preset(command.index);
    switch (command.kind)
    {
    case Kind::Target:
        dose.setTarget(preset, DoseMode::BrewByWeight, command.value, false);
        break;
    case Kind::Dose:
        dose.setTarget(preset, DoseMode::Volumetric, command.value, false);
        break;
    case Kind::TimedDose:
        dose.setTarget(preset, DoseMode::Timed, command.value, false);
        break;
    case Kind::ClearTarget:
        if (command.value == dose.editRevision())
            dose.clearTarget(preset, false);
        break;
    case Kind::ConfirmMode:
        if (command.value == dose.editRevision())
            dose.setMode(DoseMode(command.index), true, false);
        break;
    case Kind::Cleaning:
    {
        cleaning::Settings values;
        values.*cleaning::fields[command.index] = command.value;
        settings.editCleaning(1u << command.index, values, false);
    }
    break;
    case Kind::ResetAll:
        state.usageCounters().resetAll();
        break;
    case Kind::ResetGroup:
        state.usageCounters().resetGroup(command.index);
        break;
    case Kind::ResetGroupCounter:
        state.usageCounters().reset(command.index, usage::Group(command.value));
        break;
    case Kind::ResetMachineCounter:
        state.usageCounters().reset(usage::Machine(command.index));
        break;
    case Kind::ResetCleaning:
        state.usageCounters().resetCleaning(command.index);
        break;
    case Kind::ClearDiagnostics:
        diagnostics::journal.clear();
        break;
    case Kind::DoseName:
    case Kind::MachineName:
    {
        const auto end = std::find(command.text.begin(), command.text.end(), '\0');
        const std::string_view name(command.text.data(), size_t(end - command.text.begin()));
        if (command.kind == Kind::MachineName)
            network::setDisplayName(name);
        else
            dose.setName(preset, name, false);
        break;
    }
    case Kind::TeaTime:
        settings.writeTeaWaterSetting(command.value);
        break;
    case Kind::ProgramWeight:
        if (dose.ready() && dose.settings().mode != DoseMode::BrewByWeight)
        {
            // Both transitions enforce the same scale reservation; Armed also requires Open.
            settings.teach(scale::Program::Open, 0, false);
            settings.teach(scale::Program::Armed, command.value, false);
        }
        break;
    case Kind::Calibrate:
        control.calibrate(1, command.index);
        break;
    case Kind::AssignScale:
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
        control.setScaleAssignments(primary, secondary, false, store);
        break;
    }
    default:
        break; // An unrecognized ingress command cannot become a preset write.
    }
}

void publishMaintenance(const VolumetricsHelper &settings, StateHandler &state, const scale::Activity &activity)
{
    if (!network::maintenanceRequested())
        return;
    const auto &control = settings.scale;
    static Maintenance maintenance;
    maintenance.settings = settings.cleaning();
    maintenance.cleaningStorage = settings.cleaningStorage();
    maintenance.cleaning = state.cleaningStatus();
    maintenance.usage = state.usageCounters().values();
    maintenance.health = diagnostics::health();
    maintenance.diagnostics = diagnostics::journal.entries();
    maintenance.doses = settings.dose.settings();
    maintenance.scale = control.scaleIdentity();
    maintenance.program = activity.teaching;
    maintenance.calibration = control.calibrationState();
    maintenance.teaMs = settings.getTeaWaterSetting();
    maintenance.secondaryScale = control.secondaryIdentity();
    maintenance.calibrationGroup = uint8_t(control.calibrationTarget());
    for (int group = firstGroup; group < int(firstGroup + groupCount); ++group)
    {
        const auto &reading = activity.groups[group - 1];
        maintenance.groupScales[group - 1] = {reading.link, reading.tenths == INT32_MIN ? shots::unknownWeight : reading.tenths};
    }
    network::publishMaintenance(maintenance);
}
}
