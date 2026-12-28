#include "Radios.h"

#include <esp_mac.h>
#include "Log.h"
#include "ble/Ble.h"
#include "network/HomeAssistantMachine.h"
#include "network/Network.h"
#include "protocol/Published.h"
#include "state/StateHandler.h"
#include "storage/ShotHistory.h"

void Radios::start()
{
    uint8_t mac[6];
    if (esp_efuse_mac_get_default(mac) != ESP_OK)
    {
        appLog("BLE", "Factory MAC unavailable; continuing with USB only");
        return;
    }
    network::start(telemetry::deviceName(mac).data());
    startBle(mac);
}

void Radios::processCommands(CommandAccess atStart)
{
    network::pause(firmwareUpdate::needsBleRadio());
    const auto access = machine.commandAccess(atStart);
    network::processSettings(editsBlocked(access));
    network::setCommandAccess(access);
    homeAssistant::processCommand(settings, machine, store, access);

    static protocol::Session bleSession;
    protocol::Request request;
    if (const auto token = takeProtocolRequest(request))
    {
        if (bleSession.token != token)
            bleSession = {token, 0};
        // Home Assistant may have claimed or released programming in this pass.
        const protocol::Machine target{settings, machine, history, store, machine.commandAccess(atStart)};
        publishProtocolReply(protocol::execute(target, bleSession, request));
    }
    network::setCommandAccess(machine.commandAccess());
}

void Radios::publish(const telemetry::Snapshot &snapshot)
{
    const auto &doses = settings.dose.settings();
    const auto activity = settings.scale.activity(machine.scaleWanted());
    const auto &log = history.entries();
    publishSnapshot({snapshot, doses.names, settings.dose.editRevision(), activity, doses.mode, doses.targets,
                     log.records[shots::newest(log) % shots::capacity]});
    homeAssistant::publishDetails(settings, machine, activity);
}
