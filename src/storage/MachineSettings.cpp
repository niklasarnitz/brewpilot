#include "storage/MachineSettings.h"

#include "Log.h"
#include <inttypes.h>

MachineSettings::MachineSettings(PreferenceHelper &preferences)
    : preferences(preferences),
      scale(programming, [this](const ScaleControl::Correction &correction) { dose.recordCorrection(correction); }),
      dose(preferences, programming, scale), cleaning(preferences), tea(preferences) {}

void MachineSettings::logDoses() const
{
    if (const auto &settings = dose.settings(); settings.mode != DoseMode::BrewByWeight)
    {
        constexpr const char *labels[]{"Left Single Espresso", "Left Double Espresso", "Right Single Espresso", "Right Double Espresso"};
        const bool timed = settings.mode == DoseMode::Timed;
        appLog("NVS", "%s Settings:", timed ? "Timed" : "Volumetric");
        for (unsigned i = 0; i < settings.targets.size(); ++i)
            appLog("NVS", "%s: %" PRIu32 " %s", labels[i], settings.targets[i], timed ? "ms" : "pulses");
    }
    appLog("NVS", "Tea Water: %" PRIu32 " ms", tea.duration());
}

void MachineSettings::setup()
{
    scale.loadSelection(preferences);
    dose.load();
    cleaning.load();
    tea.load();
    scale.loadCalibration(preferences);
    logDoses();
}

void MachineSettings::maintain()
{
    scale.recover(preferences);
    dose.recover();
    cleaning.recover();
    tea.recover();
    dose.persistCorrection();
}

void MachineSettings::queueLearnedDose(Preset preset, uint64_t value)
{
    if (programming.claim(ProgrammingTarget::PENDING))
        dose.queueLearnedTarget(preset, value);
}

void MachineSettings::queueLearnedTea(uint32_t elapsed)
{
    if (elapsed && programming.claim(ProgrammingTarget::PENDING))
        tea.queueLearned(elapsed);
}

void MachineSettings::saveLearned()
{
    if (const auto learned = scale.learned(); learned.pulses && learned.preset == Preset::None)
        scale.saveCalibration(preferences, learned);
    else if (const auto result = dose.persistLearnedTarget(); result && learned.group)
        scale.finishSession(*result == CommandResult::Ok);
    if (tea.learnedPending() && !scale.anyActive())
        tea.persistLearned();
    if (!tea.learnedPending())
        programming.release(ProgrammingTarget::PENDING);
}

bool MachineSettings::scaleEnabled() const
{
    return dose.settings().mode == DoseMode::BrewByWeight || scale.enabled();
}
