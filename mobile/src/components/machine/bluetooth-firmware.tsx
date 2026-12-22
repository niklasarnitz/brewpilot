import { Action } from '@/components/ui/action';
import { Card } from '@/components/ui/card';
import { Text } from '@/components/ui/text';
import type { Session } from '@/context/machine';
import type { useFirmware } from '@/hooks/use-firmware';

export function BluetoothFirmware({ board, firmware, busy = false, blocked = false }: Readonly<{
  board: Session['board'];
  firmware: ReturnType<typeof useFirmware>;
  busy?: boolean;
  blocked?: boolean;
}>) {
  const { release, checking, error, setError, check } = firmware;
  const checkLabel = error ? 'Retry' : 'Check for updates';

  async function install() {
    if (!board?.install || !release || busy || blocked) return;
    setError('');
    try {
      await board.install(release);
    } catch (e) {
      setError(e instanceof Error ? e.message : 'Update failed. Reconnect to try again.');
    }
  }

  const development = board && !/^v\d+\.\d+\.\d+$/.test(board.firmware);
  return (
    <>
      {release ? (
        <Card className="gap-3">
          <Text variant="detail" tone="muted">Bluetooth · Phone downloads the update</Text>
          <Text variant="headline">
            {development ? 'Stable firmware' : 'Update available'} · {release.version}
          </Text>
          <Text className="font-semibold">What’s new</Text>
          <Text selectable>{release.notes}</Text>
        </Card>
      ) : (
        board?.install &&
        !error && (
          <Text tone="muted">
            {checking ? 'Checking for updates…' : 'No compatible update available.'}
          </Text>
        )
      )}
      {!!error && (
        <Text selectable accessibilityRole="alert" tone="error">
          {error}
        </Text>
      )}
      {release && development && (
        <Text variant="detail" tone="muted">
          This replaces a development build. The stable release may be older.
        </Text>
      )}
      {release && (
        <Text variant="detail" tone="muted">
          {busy
            ? 'Wait until the machine is idle and has been on for 30 seconds.'
            : 'The machine will restart. Keep it powered on and the app open during installation.'}
        </Text>
      )}
      {release && (
        <Action label={`Install ${release.version} over Bluetooth`} off={busy || blocked} run={() => void install()} />
      )}
      {board?.install && !release && (
        <Action
          primary
          label={checking ? 'Checking…' : `${checkLabel} over Bluetooth`}
          off={checking}
          run={check}
        />
      )}
    </>
  );
}
