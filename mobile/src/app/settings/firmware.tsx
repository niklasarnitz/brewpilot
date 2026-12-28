import { use } from 'react';
import { Stack } from 'expo-router';
import { BluetoothFirmware } from '@/components/machine/bluetooth-firmware';
import { Card } from '@/components/ui/card';
import { SettingsScroll } from '@/components/ui/settings-scroll';
import { Text } from '@/components/ui/text';
import { Installation } from '@/components/update-progress';
import { MachineContext } from '@/context/machine';
import { isBusy, isProgramOpen, writeBlock } from '@/lib/activities';
import { appBuild } from '@/lib/app-build';

export default function FirmwareSettings() {
  const session = use(MachineContext)!;
  const { snapshot, updating, firmware, board } = session;
  const starting = !snapshot || snapshot.uptime < 30;
  const blocked = writeBlock({
    online: session.connected && !session.reconnecting, busy: isBusy(session), programOpen: isProgramOpen(session),
  }) ?? (starting ? 'Available once the machine has been on for 30 seconds' : undefined);
  if (updating)
    return (
      <>
        <Stack.Screen options={{ headerShown: false, gestureEnabled: false }} />
        <Installation progress={updating} version={updating.version} />
      </>
    );
  return (
    <SettingsScroll>
      <Stack.Screen options={{ headerShown: true, gestureEnabled: true }} />
      <Card className="gap-1">
        <Text variant="headline">{snapshot?.model}</Text>
        {board ? <Text selectable variant="detail" tone="muted">Installed {board.firmware}</Text>
          : <Text variant="detail" tone="muted">Reading the firmware version…</Text>}
        {board && <Text variant="detail" tone="muted">PCB {board.pcb}</Text>}
        <Text selectable variant="detail" tone="muted">App {appBuild}</Text>
      </Card>
      <BluetoothFirmware board={board} firmware={firmware} blocked={blocked} />
    </SettingsScroll>
  );
}
