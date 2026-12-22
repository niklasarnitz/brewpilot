#pragma once

#include "domain/Scale.h"
#include <optional>

namespace scale
{
void startClient(bool dual);
// Call from the polling task while disabled. Retry if the previous scan or connection is still closing.
// Use only the first slot for a shared scale. A BLE address cannot occupy both slots, regardless of driver.
bool selectClientScales(std::optional<Identity> first, std::optional<Identity> second);
void cancelTare(ClientSlot slot);
Sample pollClient(ClientSlot slot, bool enabled, uint32_t tareId = 0);
} // namespace scale
