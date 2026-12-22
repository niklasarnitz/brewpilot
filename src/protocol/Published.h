#pragma once

#include "domain/Scale.h"
#include "domain/Shots.h"
#include "protocol/Telemetry.h"
#include "storage/DoseSettings.h"

// What the machine loop publishes for BLE, MQTT and the LAN, replaced as a whole on every pass.
struct Published
{
    telemetry::Snapshot machine;
    DoseNames names{};
    uint32_t doseFreshness = 0; // MQTT combines this with its action ticket; app edits use a session revision.
    scale::Activity activity{};
    DoseMode mode = DoseMode::Volumetric;
    DoseValues targets{};
    shots::Record shot{}; // The newest one; seq is zero when there is none.
};

void publishSnapshot(const Published &published);
// False until the machine loop has published once.
bool latestSnapshot(Published &published);
