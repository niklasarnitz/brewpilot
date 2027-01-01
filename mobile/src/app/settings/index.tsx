import { use } from 'react';
import { Pressable, ScrollView } from 'react-native';
import type { Href } from 'expo-router';
import { doseModeLabels, networkStatus } from '@/ble/protocol';
import { ExportDiagnostics } from '@/components/machine/export-diagnostics';
import { TabHeader } from '@/components/machine/tab-header';
import { Card } from '@/components/ui/card';
import { LinkRow, Rows } from '@/components/ui/row';
import { Text } from '@/components/ui/text';
import { MachineContext, supportsCommands, type Session } from '@/context/machine';
import { confirmChange } from '@/lib/confirm-change';

type Page = { title: string; value: string; href: Href; highlight?: boolean };

function machineRows({ balance }: Session): Page[] {
  return [
    { title: 'Doses & hot water', value: balance ? doseModeLabels[balance.mode] : '', href: '/settings/machine-doses' },
    { title: 'Scale assignment', value: '', href: '/settings/scale-assignment' },
    { title: 'Cleaning settings', value: '', href: '/settings/cleaning' },
    { title: 'Maintenance', value: '', href: '/settings/maintenance' },
    { title: 'Diagnostics', value: '', href: '/settings/diagnostics' },
  ];
}

export default function Settings() {
  const session = use(MachineContext)!;
  const { board, updating, firmware, snapshot, machineId, mqtt, setRequest } = session;
  const locked = !!updating;
  const modern = supportsCommands(session);
  const rows = modern ? machineRows(session) : [];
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
      {rows.length > 0 && (
        <Card className="py-0.5">
          <Rows>
            {rows.map(({ title, value, href, highlight }) => (
              <LinkRow key={title} label={title} value={value} href={href} tone={highlight ? 'accent' : 'muted'} />
            ))}
          </Rows>
        </Card>
      )}
      {!modern && <ExportDiagnostics />}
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
