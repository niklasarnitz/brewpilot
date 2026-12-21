#pragma once

#include "Scale.h"

namespace scale
{
void startClient();
// Synchronously revoke the current reading and any water depending on it.
void invalidateScale();
void cancelTare();
// guarding: water may flow on this weight, so a reading below minimumTenths (a lifted cup) cuts it at once.
// Otherwise a negative reading is only a weight that the next tare clears.
Sample pollClient(bool enabled, uint32_t tareId = 0, bool guarding = true);
} // namespace scale
