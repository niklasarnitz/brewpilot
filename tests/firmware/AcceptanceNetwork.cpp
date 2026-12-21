#include "Scenarios.h"
#include "network/HomeAssistant.h"
#include "network/Settings.h"

network::Command acceptanceBackflushCommand()
{
    return homeAssistant::command("backflush", "8", 1);
}

bool acceptanceLegacyNetwork(const network::Packet &packet)
{
    network::Settings decoded;
    return packet.decode(decoded, {}) && decoded.port == 1883 && !decoded.tls &&
           std::string_view(decoded.ssid) == "Cafe" && std::string_view(decoded.host) == "broker";
}
