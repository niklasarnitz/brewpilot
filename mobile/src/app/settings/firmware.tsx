import { use } from 'react';
import { ScrollView } from 'react-native';
import { Stack } from 'expo-router';
import { Action } from '@/components/ui/action';
import { Card } from '@/components/ui/card';
import { Text } from '@/components/ui/text';
import { Installation } from '@/components/update-progress';
import { MachineContext } from '@/context/machine';
import { isBusy } from '@/lib/activities';

export default function FirmwareSettings() {
  const session = use(MachineContext)!;
  const { snapshot, updating, wash, firmware } = session;
  const board = session.board!;
  const { release, checking, error, setError, check } = firmware;
  const checkLabel = error ? 'Retry' : 'Check for updates';
  const busy = isBusy(session) || !snapshot || snapshot.uptime < 30 || !!wash?.saving;

  async function install() {
    if (!board.install || !release || busy) return;
    setError('');
    try {
      await board.install(release);
    } catch (e) {
      setError(e instanceof Error ? e.message : 'Update failed. Reconnect to try again.');
    }
  }

  const development = !/^v\d+\.\d+\.\d+$/.test(board.firmware);
  if (updating && release)
    return (
      <>
        <Stack.Screen options={{ headerShown: false, gestureEnabled: false }} />
        <Installation progress={updating} version={release.version} />
      </>
    );
  return (
    <ScrollView
      contentInsetAdjustmentBehavior="automatic"
      contentContainerClassName="gap-4 px-4 py-4 ios:px-5"
    >
      <Card className="gap-1">
        <Text variant="headline">{snapshot?.model}</Text>
        <Text selectable variant="detail" tone="muted">
          PCB {board.pcb} · Installed {board.firmware}
        </Text>
      </Card>
      {release ? (
        <Card className="gap-3">
          <Text variant="headline">
            {development ? 'Stable firmware' : 'Update available'} · {release.version}
          </Text>
          <Text className="font-semibold">What’s new</Text>
          <Text selectable>{release.notes}</Text>
        </Card>
      ) : (
        board.install &&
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
        <Action primary label={`Install ${release.version}`} off={busy} run={() => void install()} />
      )}
      {board.install && !release && (
        <Action
          primary
          label={checking ? 'Checking…' : checkLabel}
          off={checking}
          run={check}
        />
      )}
    </ScrollView>
  );
}
