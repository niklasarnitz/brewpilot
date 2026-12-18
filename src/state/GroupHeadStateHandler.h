#pragma once

#include <atomic>
#include <stdint.h>
#include "ble/Shots.h"
#include "ble/Telemetry.h"

#include "input/ButtonEvents.h"
#include "state/State.h"
#include "storage/ShotHistory.h"
#include "storage/VolumetricsHelper.h"

class GroupHeadStateHandler
{
    VolumetricsHelper &volumetricsHelper;
    ShotHistory &history;
    const GroupHeadButtonEvent &event;
    bool &isExtracting;

    ProgrammingTarget &programmingTarget;
    const ProgrammingTarget ownTarget;

    GroupHeadButtonEvent &activeButton;

    uint32_t targetPulses = 0;
    // Only the ISR increments this monotonic counter; the loop never resets it.
    std::atomic<uint32_t> pulseCounter{0};
    uint32_t pulsesAtStart = 0;
    // The latest pulse count seen while a dose or learning shot runs, and when it last changed.
    uint32_t lastPulseCount = 0;
    uint32_t lastPulseAt = 0;

    int groupNumber;

    bool isAutoBackflushing = false;
    int autoBackflushCycle = 0;
    uint32_t autoBackflushStartTime = 0;
    static constexpr uint32_t EXTRACT_DURATION_MS = 10000;
    static constexpr uint32_t PAUSE_DURATION_MS = 5000;

    // The operation's shot record, from the first time water flows until the operation ends.
    shots::Record shot{};
    shots::Outcome outcome = shots::Outcome::Stopped;
    uint32_t openedAt = 0;
    bool recording = false, wasExtracting = false;

public:
    GroupHeadStateHandler(bool &isExtracting, GroupHeadButtonEvent &activeButton,
                          const GroupHeadButtonEvent &event, VolumetricsHelper &volumetricsHelper,
                          ShotHistory &history, ProgrammingTarget &programmingTarget, int groupNumber);

    void handleState();
    telemetry::Group snapshot() const;

    // Runs in interrupt context and is placed in IRAM.
    void flowMeterPulseInterrupt();

    void stop();
    // Stops on a safety interlock; the shot record says it was aborted.
    void abort();

private:
    void update();

    void startExtraction(uint32_t totalPulses);
    void handleScaleDose(uint32_t totalPulses);
    void handleExtraction(uint32_t currentPulses);

    void startAutoBackflush();

    void handleAutoBackflush();

    void stopAutoBackflush();
};
