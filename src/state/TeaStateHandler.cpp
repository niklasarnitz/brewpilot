#include "state/TeaStateHandler.h"

#include "Log.h"

TeaStateHandler::TeaStateHandler(const ButtonEvent &buttons, State &state, MachineSettings &machineSettings)
    : buttons(buttons),
      isExtractingTeaWater(state.isExtractingTeaWater),
      machineSettings(machineSettings) {}

void TeaStateHandler::stop()
{
    isExtractingTeaWater = false;
    machineSettings.programming.release(ProgrammingTarget::TEA);
}

void TeaStateHandler::handleState(uint32_t now)
{
    auto &programming = machineSettings.programming;
    const auto setting = machineSettings.tea.duration();
    if (buttons.teaReleased)
        stopOnly = false;
    else if (wasReleased ? isExtractingTeaWater : setting != previousSetting)
        stopOnly = true;
    wasReleased = buttons.teaReleased;
    previousSetting = setting;

    // A Stop contact may still be debouncing at timeout. Neither it nor a contact
    // that predates a settings edit may start water or arm learning before release.
    if (!stopOnly && buttons.tea == ButtonEventType::BUTTON_HELD && machineSettings.tea.canProgram() &&
        programming.claim(ProgrammingTarget::TEA))
    {
        isExtractingTeaWater = false;
        appLog("HOT WATER", "Entered programming; press the hot water key to start learning");
        return;
    }

    const bool learning = programming.keypad() == ProgrammingTarget::TEA;
    if (isExtractingTeaWater)
    {
        // Each scan interval can wrap millis(); their sum must not wrap at the maximum preset.
        elapsed += uint32_t(now - lastSample);
        lastSample = now;
        if (buttons.tea == ButtonEventType::BUTTON_PRESSED)
        {
            stop();
            if (learning && elapsed <= UINT32_MAX)
                machineSettings.queueLearnedTea(uint32_t(elapsed));
        }

        else if (elapsed >= duration)
        {
            appLog("HOT WATER", "Stop dispensing");
            stop();
        }
    }
    else if (!stopOnly && buttons.tea == ButtonEventType::BUTTON_PRESSED && (setting != 0 || learning))
    {
        appLog("HOT WATER", "Start dispensing");
        duration = learning ? UINT32_MAX : setting;
        isExtractingTeaWater = true;
        elapsed = 0;
        lastSample = now;
    }
}
