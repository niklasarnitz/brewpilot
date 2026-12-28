#pragma once

#include <optional>
#include <stdint.h>
#include "domain/Shots.h"
#include "state/FlowMeter.h"
#include "state/LiveShot.h"
#include "storage/ShotHistory.h"
#include "storage/UsageCounters.h"

// Accounts for the water one group's valve actually let through: wear for every opening, and a record,
// live curve and beverage count for shots. It never decides when the valve opens or closes.
class ShotTracker
{
public:
    // How the operation ended the shot.
    struct Ending
    {
        shots::Outcome outcome = shots::Outcome::Stopped;
        bool interrupted = false;
        bool programmingEntry = false;
    };

    ShotTracker(ShotHistory &history, usage::Counters &counters, int groupNumber);

    void valveOpened(FlowMeter::Sample flow);
    // After valveOpened(), unless the water is a backflush.
    void beginShot(const shots::Record &details, int16_t weight);
    void sample(FlowMeter::Sample flow, int16_t weight, bool closing);
    // After the closing sample.
    void finishShot(const Ending &ending, uint32_t elapsed, int16_t weight, bool awaitingWeight);

    bool recording() const;
    // Only while recording.
    bool byWeight() const;
    // The meter when the valve last opened.
    const FlowMeter::Sample &opening() const;
    const shots::LiveShot &liveShot() const;

private:
    ShotHistory &history;
    usage::Counters &counters;
    const int groupNumber;
    FlowMeter::Sample baseline{};
    FlowMeter::Sample latest{};
    std::optional<shots::Record> shot;
    shots::LiveShot live;
};
