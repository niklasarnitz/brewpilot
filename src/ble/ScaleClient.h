#pragma once

#include "Scale.h"

namespace scale
{
void startClient();
// Synchronously revoke the current reading and any water depending on it.
void invalidateScale();
void cancelTare();
Sample pollClient(bool enabled, uint32_t tareId = 0);
} // namespace scale
