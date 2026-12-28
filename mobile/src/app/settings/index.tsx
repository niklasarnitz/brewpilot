import { useFocusEffect } from 'expo-router';
import { use, useCallback } from 'react';
import { machineCommands } from '@/ble/machine-settings';
import { Disconnect } from '@/components/machine/disconnect';
import { MachineCard } from '@/components/machine/machine-card';
import { TabPage } from '@/components/machine/tab-header';
import { Card } from '@/components/ui/card';
import { LinkRow, Rows } from '@/components/ui/row';
import { MachineContext } from '@/context/machine';
import { networkSummary } from '@/lib/network';

export default function Settings() {
  const session = use(MachineContext)!;
  const { board, connected, updating, firmware, mqtt, nameRead, request, setRequest } = session;
  const online = connected && !updating;
  // Another phone or Home Assistant may have changed the name.
  useFocusEffect(useCallback(() => {
    if (online) void machineCommands(request).machineName().then(nameRead, () => {});
  }, [online, request, nameRead]));
  const network = mqtt ? networkSummary(mqtt) : undefined;
  const nextFirmware = firmware.release?.version;

  return (
    <TabPage title="Settings">
      <MachineCard session={session} />
      <Card className="py-0.5">
        <Rows>
          <LinkRow href="/settings/scale" label="Scale" />
          <LinkRow href="/settings/cleaning" label="Cleaning" />
          <LinkRow href="/settings/usage" label="Usage" />
          {/* The values follow once they are read. */}
          <LinkRow href="/settings/network" label="Wi-Fi & MQTT" value={mqtt === null ? 'Not available' : network} />
          <LinkRow href="/settings/firmware" label="Firmware"
            tone={nextFirmware ? 'accent' : 'muted'} value={nextFirmware ? `Update ${nextFirmware}` : board?.firmware} />
          {/* Also while reconnecting: it leads to the logs. */}
          <LinkRow href="/settings/diagnostics" label="Diagnostics" />
        </Rows>
      </Card>
      <Disconnect off={!!updating} setRequest={setRequest} />
    </TabPage>
  );
}
