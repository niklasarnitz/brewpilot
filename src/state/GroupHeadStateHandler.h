#pragma once

#include <atomic>
#include <stdint.h>
#include "ble/Telemetry.h"

#include "input/ButtonEvents.h"
#include "state/State.h"
#include "storage/VolumetricsHelper.h"

class GroupHeadStateHandler
{
    VolumetricsHelper &volumetricsHelper;
    const GroupHeadButtonEvent &event;
    bool &isExtracting;

    ProgrammingTarget &programmingTarget;
    const ProgrammingTarget ownTarget;

    GroupHeadButtonEvent &activeButton;

    uint32_t targetPulses = 0;
    // Only the ISR increments this monotonic counter; the loop never resets it.
    std::atomic<uint32_t> pulseCounter{0};
    uint32_t pulsesAtStart = 0;

    int groupNumber;

    bool isAutoBackflushing = false;
    int autoBackflushCycle = 0;
    uint32_t autoBackflushStartTime = 0;
    static constexpr uint32_t EXTRACT_DURATION_MS = 10000;
    static constexpr uint32_t PAUSE_DURATION_MS = 5000;

public:
    GroupHeadStateHandler(bool &isExtracting, GroupHeadButtonEvent &activeButton,
                          const GroupHeadButtonEvent &event, VolumetricsHelper &volumetricsHelper,
                          ProgrammingTarget &programmingTarget, int groupNumber);

    void handleState();
    telemetry::Group snapshot() const;

    // Runs in interrupt context and is placed in IRAM.
    void flowMeterPulseInterrupt();

    void stop();

private:
    void startExtraction(uint32_t totalPulses);
    void handleScaleDose(uint32_t totalPulses);
    void handleExtraction(uint32_t currentPulses);

    void startAutoBackflush();

    void handleAutoBackflush();

    void stopAutoBackflush();
};
