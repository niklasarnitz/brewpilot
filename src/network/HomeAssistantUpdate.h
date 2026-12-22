#pragma once

#include <functional>
#include <string_view>

namespace homeAssistant::firmware
{
// Append to brewpilot/<hardware ID>. Publish both retained on change and after reconnect.
inline constexpr auto stateSuffix = "/firmware/state";
inline constexpr auto attributesSuffix = "/firmware/status";
inline constexpr std::string_view installKey = "firmware_install"; // Payload: the current ticket.
inline constexpr std::string_view checkKey = "firmware_check";
inline constexpr std::string_view checkPayload = "check";

// Publishes retained config for the native update entity and the manual check button.
bool discovery(std::string_view id, std::string_view name, std::string_view availability, std::string_view ticket,
               const std::function<bool(const char *, const char *)> &publish);
} // namespace homeAssistant::firmware
