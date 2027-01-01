import { use } from 'react';
import { Pressable, ScrollView } from 'react-native';
import { TabHeader } from '@/components/machine/tab-header';
import { Card } from '@/components/ui/card';
import { LinkRow, Rows } from '@/components/ui/row';
import { Text } from '@/components/ui/text';
import { MachineContext } from '@/context/machine';
import { confirmChange } from '@/lib/confirm-change';
import { networkSummary } from '@/lib/network';

export default function Settings() {
  const { board, updating, firmware, snapshot, machineId, mqtt, setRequest } = use(MachineContext)!;
  const locked = !!updating;
  const network = mqtt ? networkSummary(mqtt) : undefined;
  const nextFirmware = firmware.release?.version;

  function disconnect() {
    confirmChange('Disconnect from machine?', 'You can reconnect from the start screen.',
      'Disconnect', () => setRequest());
  }

  return (
    <ScrollView
      className="bg-page"
      contentInsetAdjustmentBehavior="automatic"
      contentContainerClassName="gap-4 px-4 pb-5 ios:px-5"
    >
      <TabHeader title="Settings" />
      <Card className="gap-1">
        <Text variant="headline">{snapshot?.model}</Text>
        <Text selectable variant="detail" tone="muted">
          Machine ID · {machineId}
        </Text>
        {board && (
          <Text variant="detail" tone="muted">
            PCB revision · {board.pcb}
          </Text>
        )}
      </Card>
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
      <Pressable
        accessibilityRole="button"
        accessibilityState={{ disabled: locked }}
        disabled={locked}
        onPress={disconnect}
        className={`min-h-14 items-center justify-center rounded-3xl bg-card px-4 active:opacity-60 ${locked ? 'opacity-40' : ''}`}
      >
        <Text className="font-medium" tone="error">
          Disconnect
        </Text>
      </Pressable>
    </ScrollView>
  );
}
