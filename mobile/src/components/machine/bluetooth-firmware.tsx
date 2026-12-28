import { useCallback } from 'react';
import { Action } from '@/components/ui/action';
import { Card } from '@/components/ui/card';
import { Notice } from '@/components/ui/notice';
import { Text } from '@/components/ui/text';
import type { Session } from '@/context/machine';
import type { useFirmware } from '@/hooks/use-firmware';

export function BluetoothFirmware({ board, firmware, blocked }: Readonly<{
  board: Session['board'];
  firmware: ReturnType<typeof useFirmware>;
  // Why installing is not possible now.
  blocked?: string;
}>) {
  const { release, checking, error, setError, check } = firmware;
  const checkLabel = error ? 'Retry' : 'Check for updates';

  const install = useCallback(async () => {
    if (!board?.install || !release || blocked) return;
    setError('');
    try {
      await board.install(release);
    } catch (e) {
      setError(e instanceof Error ? e.message : 'Update failed. Reconnect to try again.');
    }
  }, [blocked, board, release, setError]);

  const development = board && !/^v\d+\.\d+\.\d+$/.test(board.firmware);
  return (
    <>
      {release ? (
        <Card className="gap-3">
          <Text variant="detail" tone="muted">Phone downloads the update</Text>
          <Text variant="headline">
            {development ? 'Stable firmware' : 'Update available'} · {release.version}
          </Text>
          <Text className="font-semibold">What’s new</Text>
          <Text selectable>{release.notes}</Text>
        </Card>
      ) : (
        board?.install &&
        !error &&
        !checking && <Text tone="muted">No compatible update available.</Text>
      )}
      <Notice message={error} />
      {release && development && (
        <Text variant="detail" tone="muted">
          This replaces a development build. The stable release may be older.
        </Text>
      )}
      {release && (
        <Text variant="detail" tone="muted">
          {blocked ??
            'The machine will restart. Keep it powered on and the app open during installation.'}
        </Text>
      )}
      {release && (
        <Action primary label={`Install ${release.version} over Bluetooth`} off={!!blocked} run={install} />
      )}
      {board?.install && !release && (
        <Action
          primary
          label={checking ? 'Checking…' : checkLabel}
          off={checking}
          run={check}
        />
      )}
    </>
  );
}
