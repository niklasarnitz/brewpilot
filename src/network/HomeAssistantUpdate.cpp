#include "network/HomeAssistantUpdate.h"
#include "config/BuildIdentity.h"
#include "utils/Json.h"

namespace homeAssistant::firmware
{
using json::quote;

bool discovery(std::string_view id, std::string_view name, std::string_view availability, std::string_view ticket,
               const std::function<bool(const char *, const char *)> &publish)
{
    const auto base = std::string("brewpilot/").append(id);
    std::string common = R"(,"availability_topic":)";
    quote(common, availability).append(R"(,"retain":false,"device":{"identifiers":[)");
    quote(common, id).append(R"(],"name":)");
    quote(common, name).append(R"(,"manufacturer":"BrewPilot","model":)");
    quote(common, build::machine).append(R"(,"sw_version":)");
    quote(common, build::version).append(R"(,"hw_version":)");
    quote(common, BREWPILOT_PCB_REV).append("}}");

    const auto topic = std::string("homeassistant/update/").append(id).append("/firmware/config");
    std::string json = R"({"name":"Firmware","device_class":"firmware","unique_id":)";
    quote(json, std::string(id).append("_firmware")).append(R"(,"state_topic":)");
    quote(json, std::string(base).append(stateSuffix)).append(R"(,"json_attributes_topic":)");
    quote(json, std::string(base).append(attributesSuffix));
    if (!ticket.empty())
    {
        json += R"(,"payload_install":)";
        quote(json, ticket).append(R"(,"command_topic":)");
        quote(json, std::string(base).append("/").append(installKey).append("/set"));
    }
    json += common;
    if (!publish(topic.c_str(), json.c_str()))
        return false;

    const auto checkTopic = std::string("homeassistant/button/").append(id).append("/firmware_check/config");
    json = R"({"name":"Check for firmware update","entity_category":"config","unique_id":)";
    quote(json, std::string(id).append("_firmware_check")).append(R"(,"payload_press":)");
    quote(json, checkPayload).append(R"(,"command_topic":)");
    quote(json, std::string(base).append("/").append(checkKey).append("/set")) += common;
    return publish(checkTopic.c_str(), json.c_str());
}
} // namespace homeAssistant::firmware
