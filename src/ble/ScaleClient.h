#pragma once

#include "Scale.h"
#include <optional>

namespace scale
{
void startClient();
// Call from the polling task while disabled. Retry if the previous scan or connection is still closing.
bool selectClientScale(std::optional<Identity> selection);
// Synchronously revoke the current reading and any water depending on it.
void invalidateScale();
void cancelTare();
// Cut water on cup removal while running or as soon as readings carry the requested tare ID.
Sample pollClient(bool enabled, uint32_t tareId = 0, bool guarding = true);
} // namespace scale
