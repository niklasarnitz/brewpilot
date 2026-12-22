#pragma once

#include "domain/Scale.h"
#include <mutex>
#include <optional>

namespace scale
{
void startClient(bool dual);
// Call from the polling task while disabled. Retry if the previous scan or connection is still closing.
// Use only the first slot for a shared scale. A BLE address cannot occupy both slots, regardless of driver.
bool selectClientScales(std::optional<Identity> first, std::optional<Identity> second);
// List supported scales by advertised name, starting from an empty list. Disable polling meanwhile:
// a connected scale does not advertise. Searching never connects to a scale or changes the selection.
void searchClient(bool enabled);
SearchResults searchResults();
void cancelTare(ClientSlot slot);
// Hold from the final zero check through relay application. Radio callbacks only publish samples.
inline std::mutex openingMutex;
Sample pollClient(ClientSlot slot, bool enabled, uint32_t tareId = 0);
} // namespace scale
