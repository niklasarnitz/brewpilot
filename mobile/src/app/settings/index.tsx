import { use } from 'react';
import { Pressable, ScrollView } from 'react-native';
import type { Href } from 'expo-router';
import { networkStatus } from '@/ble/protocol';
import { TabHeader } from '@/components/machine/tab-header';
import { Card } from '@/components/ui/card';
import { LinkRow, Rows } from '@/components/ui/row';
import { Text } from '@/components/ui/text';
import { MachineContext } from '@/context/machine';
import { confirmChange } from '@/lib/confirm-change';

type Page = { title: string; value: string; href: Href; highlight?: boolean };

const machineRows: Page[] = [
  { title: 'Scale', value: '', href: '/settings/scale' },
  { title: 'Cleaning', value: '', href: '/settings/cleaning' },
  { title: 'Usage', value: '', href: '/settings/usage' },
  { title: 'Diagnostics', value: '', href: '/settings/diagnostics' },
];

export default function Settings() {
  const { board, updating, firmware, snapshot, machineId, mqtt, setRequest } = use(MachineContext)!;
  const locked = !!updating;
  // Also while reconnecting: Diagnostics leads to the logs.
  const rows = [...machineRows];
  if (mqtt)
    rows.push({
      title: 'Wi-Fi & MQTT',
      value: networkStatus(mqtt.link, mqtt.config),
      href: '/settings/network',
    });
  const nextFirmware = firmware.release?.version;
  if (board)
    rows.push({
      title: 'Firmware',
      value: nextFirmware ? `Update ${nextFirmware}` : board.firmware,
      href: '/settings/firmware',
      highlight: !!nextFirmware,
    });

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
          {rows.map(({ title, value, href, highlight }) => (
            <LinkRow key={title} label={title} value={value} href={href} tone={highlight ? 'accent' : 'muted'} />
          ))}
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
