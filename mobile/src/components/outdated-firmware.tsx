import { BluetoothFirmware } from '@/components/machine/bluetooth-firmware';
import { Action } from '@/components/ui/action';
import { Card } from '@/components/ui/card';
import { Notice } from '@/components/ui/notice';
import { SettingsScroll } from '@/components/ui/settings-scroll';
import { Text } from '@/components/ui/text';
import { Installation } from '@/components/update-progress';
import type { Session } from '@/context/machine';
import type { useFirmware } from '@/hooks/use-firmware';

// Replaces the tabs while the machine runs firmware that this app can only update.
export function OutdatedFirmware({ session, firmware }: Readonly<{
  session: Session;
  firmware: ReturnType<typeof useFirmware>;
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
      <Card className="gap-1">
        <Text variant="headline">{board?.name}</Text>
        <Text selectable variant="detail" tone="muted">Installed {board?.firmware}</Text>
        <Text variant="detail" tone="muted">PCB {board?.pcb}</Text>
      </Card>
      {reconnecting && (
        <Text accessibilityLiveRegion="polite" variant="detail" tone="muted">Connection lost. Reconnecting…</Text>
      )}
      <Notice message={notice} dismissLabel="Dismiss machine message" onDismiss={dismissNotice} />
      <Notice message={installNotice} dismissLabel="Dismiss firmware update result" onDismiss={dismissInstallNotice} />
      <BluetoothFirmware board={board} firmware={firmware} />
      <Action label="Disconnect" run={() => setRequest()} />
    </SettingsScroll>
  );
}
