import { use } from 'react';
import { Stack } from 'expo-router';
import { BluetoothFirmware } from '@/components/machine/bluetooth-firmware';
import { MachineCard } from '@/components/machine/machine-card';
import { SettingsScroll } from '@/components/ui/settings-scroll';
import { Installation } from '@/components/update-progress';
import { MachineContext } from '@/context/machine';
import { isBusy, isProgramActive, writeBlock } from '@/lib/activities';

export default function FirmwareSettings() {
  const session = use(MachineContext)!;
  const { snapshot, updating, firmware, board } = session;
  const starting = !snapshot || snapshot.uptime < 30;
  const blocked = writeBlock({
    online: session.connected && !session.reconnecting, busy: isBusy(session), programActive: isProgramActive(session),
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
      <MachineCard session={session} />
      <BluetoothFirmware board={board} firmware={firmware} blocked={blocked} />
    </SettingsScroll>
  );
}
