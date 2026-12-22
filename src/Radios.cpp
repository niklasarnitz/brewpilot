#include "Radios.h"

#include <esp_mac.h>
#include "Log.h"
#include "ble/Ble.h"
#include "network/HomeAssistantMachine.h"
#include "network/LanCommands.h"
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
    network::start(telemetry::deviceName(mac).data(), telemetry::factoryId(mac).data());
    startBle(mac);
}

void Radios::processCommands(const State &state, bool waterOperationBlocked, bool wasProgramming)
{
    // Each queue can claim programming. Recheck before serving the next one.
    const auto programming = [&] { return wasProgramming || state.programming.busy(); };
    network::pause(firmwareUpdate::needsBleRadio());
    network::processSettings(waterOperationBlocked || programming());
    network::setCommandBusy(waterOperationBlocked, programming());
    homeAssistant::processCommand(settings, machine, store, waterOperationBlocked, !waterOperationBlocked && !programming());

    const auto access = [&] {
        const bool reserved = programming();
        return protocol::Machine{settings, machine, history, store, waterOperationBlocked || reserved,
                                 waterOperationBlocked || (reserved && !settings.scale.reservesProgramming())};
    };
    static protocol::Session bleSession;
    protocol::Request request;
    if (const auto token = takeProtocolRequest(request))
    {
        if (bleSession.token != token)
            bleSession = {token, 0};
        publishProtocolReply(protocol::execute(access(), bleSession, request));
    }
    lan::processCommands(access());
    network::setCommandBusy(state.settingsBlockedByOperation(), state.programming.busy());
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
