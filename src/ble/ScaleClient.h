#pragma once

#include "Scale.h"
#include <optional>

namespace scale
{
void startClient(bool dual = false);
// Call from the polling task while disabled. Retry if the previous scan or connection is still closing.
// Use only Primary for a shared scale. A BLE address cannot occupy both slots, regardless of driver.
bool selectClientScale(std::optional<Identity> selection);
bool selectClientScale(ClientSlot slot, std::optional<Identity> selection);
bool selectClientScales(std::optional<Identity> primary, std::optional<Identity> secondary);
// List supported scales by advertised name, starting from an empty list. Disable polling meanwhile:
// a connected scale does not advertise. Searching never connects to a scale or changes the selection.
void searchClient(bool enabled);
SearchResults searchResults();
// Synchronously revoke the current reading and any water still depending on it.
void invalidateScale(ClientSlot slot = ClientSlot::Primary);
void cancelTare(ClientSlot slot);
// Guard an opening tare or fail-closed learning session against an asynchronous cup removal.
Sample pollClient(bool enabled, uint32_t tareId = 0, bool guarding = true);
Sample pollClient(ClientSlot slot, bool enabled, uint32_t tareId = 0, bool guarding = true);
} // namespace scale
