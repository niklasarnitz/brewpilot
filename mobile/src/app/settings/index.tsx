import { use, useCallback } from 'react';
import { useFocusEffect } from 'expo-router';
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
          <LinkRow label="Scale" href="/settings/scale" />
          <LinkRow label="Cleaning" href="/settings/cleaning" />
          <LinkRow label="Usage" href="/settings/usage" />
          {/* The values follow once they are read. */}
          <LinkRow label="Wi-Fi & MQTT" value={mqtt === null ? 'Not available' : network} href="/settings/network" />
          <LinkRow label="Firmware" value={nextFirmware ? `Update ${nextFirmware}` : board?.firmware}
            tone={nextFirmware ? 'accent' : 'muted'} href="/settings/firmware" />
          {/* Also while reconnecting: it leads to the logs. */}
          <LinkRow label="Diagnostics" href="/settings/diagnostics" />
        </Rows>
      </Card>
      <Disconnect setRequest={setRequest} off={!!updating} />
    </TabPage>
  );
}
