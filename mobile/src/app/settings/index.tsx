import { use } from 'react';
import { Alert, Platform, Pressable, ScrollView } from 'react-native';
import { Host, Icon } from '@expo/ui';
import { router, type Href } from 'expo-router';
import { doseModeLabels, networkStatus } from '@/ble/protocol';
import { ExportDiagnostics } from '@/components/machine/export-diagnostics';
import { TabHeader } from '@/components/machine/tab-header';
import { Action } from '@/components/ui/action';
import { Card } from '@/components/ui/card';
import { Text } from '@/components/ui/text';
import { MachineContext, supportsCommands, type Session } from '@/context/machine';
import { useColors } from '@/theme/colors';

type Row = { title: string; value: string; href: Href; highlight?: boolean };

function machineRows({ balance, dosing, wash }: Session, modern: boolean): Row[] {
  if (modern) {
    return [
      { title: 'Doses & hot water', value: balance ? doseModeLabels[balance.mode] : '', href: '/settings/machine-doses' },
      { title: 'Scale assignment', value: '', href: '/settings/scale-assignment' },
      { title: 'Cleaning settings', value: '', href: '/settings/cleaning' },
      { title: 'Maintenance', value: '', href: '/settings/maintenance' },
      { title: 'Diagnostics', value: '', href: '/settings/diagnostics' },
    ];
  }
  const rows: Row[] = [];
  if (balance)
    rows.push({ title: 'Scale & doses', value: doseModeLabels[balance.mode], href: '/settings/scale' });
  if (dosing)
    rows.push({
      title: 'Doses',
      value: `${dosing.pulses.filter(Boolean).length} of 4 programmed`,
      href: '/settings/doses',
    });
  if (wash)
    rows.push({
      title: 'Auto backflush',
      value: `${wash.count} ${wash.count === 1 ? 'cycle' : 'cycles'}`,
      href: '/settings/backflush',
    });
  return rows;
}

export default function Settings() {
  const session = use(MachineContext)!;
  const { board, updating, firmware, lanFirmware, snapshot, machineId, wash, mqtt, connection, renewLan, setRequest } = session;
  const c = useColors();
  const locked = !!wash?.saving || !!updating;
  const modern = supportsCommands(session);
  const rows = machineRows(session, modern);
  if (mqtt)
    rows.push({
      title: 'Wi-Fi & MQTT',
      value: networkStatus(mqtt.link, mqtt.config),
      href: '/settings/network',
    });
  const nextFirmware = lanFirmware.offer?.version ?? firmware.release?.version;
  if (board || lanFirmware.connected || lanFirmware.attempt)
    rows.push({
      title: 'Firmware',
      value: nextFirmware ? `Update ${nextFirmware}` : lanFirmware.state?.installed || board?.firmware || 'View status',
      href: '/settings/firmware',
      highlight: !!nextFirmware,
    });

  function disconnect() {
    Alert.alert('Disconnect from machine?', 'You can reconnect from the start screen.', [
      { text: 'Cancel', style: 'cancel' },
      { text: 'Disconnect', style: 'destructive', onPress: () => setRequest() },
    ]);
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
        <Card className="py-0">
          {rows.map(({ title, value, href, highlight }, index) => (
            <Pressable
              key={title}
              accessibilityRole="button"
              onPress={() => router.push(href)}
              className={`min-h-14 flex-row items-center gap-3 border-line py-3 active:opacity-60 ios:min-h-12 ${index ? 'ios:border-t-hairline' : ''}`}
            >
              <Text className="flex-1">{title}</Text>
              <Text variant="detail" tone={highlight ? 'accent' : 'muted'}>
                {value}
              </Text>
              {Platform.OS === 'ios' && (
                <Host matchContents>
                  <Icon name="chevron.right" size={13} color={c.muted} />
                </Host>
              )}
            </Pressable>
          ))}
        </Card>
      )}
      {!modern && <ExportDiagnostics />}
      {connection && 'id' in connection && (
        <Action label="Set up Wi-Fi access again" off={locked} run={() => renewLan(connection)} />
      )}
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
