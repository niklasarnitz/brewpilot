import { BluetoothFirmware } from '@/components/machine/bluetooth-firmware';
import { Disconnect } from '@/components/machine/disconnect';
import { MachineCard } from '@/components/machine/machine-card';
import { Notice } from '@/components/ui/notice';
import { SettingsScroll } from '@/components/ui/settings-scroll';
import { Text } from '@/components/ui/text';
import { Installation } from '@/components/update-progress';
import type { Session } from '@/context/machine';
import type { useFirmware } from '@/hooks/use-firmware';

// Replaces the tabs while the machine runs firmware that this app can only update.
export function OutdatedFirmware({ session, firmware }: Readonly<{
  firmware: ReturnType<typeof useFirmware>;
  session: Session;
}>) {
  const { board, updating, reconnecting, notice, installNotice, dismissNotice, dismissInstallNotice, setRequest } = session;
  if (updating) return <Installation progress={updating} version={updating.version} />;
  return (
    <SettingsScroll>
      <Text accessibilityRole="header" variant="title">Firmware update required</Text>
      <Text>
        This app does not support the installed firmware. You can only install an update here. The keypad on the
        machine keeps working.
      </Text>
      <MachineCard onlyUpdate session={session} />
      {reconnecting && (
        <Text accessibilityLiveRegion="polite" tone="muted" variant="detail">Connection lost. Reconnecting…</Text>
      )}
      <Notice dismissLabel="Dismiss machine message" message={notice} onDismiss={dismissNotice} />
      <Notice dismissLabel="Dismiss firmware update result" message={installNotice} onDismiss={dismissInstallNotice} />
      <BluetoothFirmware board={board} firmware={firmware} />
      <Disconnect setRequest={setRequest} />
    </SettingsScroll>
  );
}
