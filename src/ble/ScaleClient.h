#pragma once

#include "Scale.h"

namespace scale
{
void startClient();
// Synchronously revoke the current reading and any water depending on it.
void invalidateScale();
void cancelTare();
// Cut water on cup removal while running or as soon as readings carry the requested tare ID.
Sample pollClient(bool enabled, uint32_t tareId = 0, bool guarding = true);
} // namespace scale
