#pragma once

#include "Scale.h"

namespace scale
{
void startClient();
void cancelTare();
Sample pollClient(bool enabled, uint32_t tareId = 0);
} // namespace scale
