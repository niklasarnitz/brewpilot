import { use, useState } from 'react';
import { Alert, ScrollView } from 'react-native';
import { Stack } from 'expo-router';
import { Action } from '@/components/ui/action';
import { Card } from '@/components/ui/card';
import { Text } from '@/components/ui/text';
import { Installation } from '@/components/update-progress';
import { MachineContext } from '@/context/machine';
import type { useLanFirmware } from '@/hooks/use-lan-firmware';
import { isBusy } from '@/lib/activities';
import { appBuild } from '@/lib/app-build';
import { FirmwareHttpError } from '@/lib/lan-firmware';

export default function FirmwareSettings() {
  const session = use(MachineContext)!;
  const { snapshot, updating, wash, firmware, lanFirmware, board } = session;
  const { release, checking, error, setError, check } = firmware;
  const checkLabel = error ? 'Retry' : 'Check for updates';
  const busy = isBusy(session) || !snapshot || snapshot.uptime < 30 || !!wash?.saving;
  const lanWorking = lanFirmware.state?.phase === 'installing' || lanFirmware.state?.phase === 'restarting' ||
    lanFirmware.attempt?.stage === 'sending' || lanFirmware.attempt?.stage === 'accepted';

  async function install() {
    if (!board?.install || !release || busy || lanWorking) return;
    setError('');
    try {
      await board.install(release);
    } catch (e) {
      setError(e instanceof Error ? e.message : 'Update failed. Reconnect to try again.');
    }
  }

  const development = board && !/^v\d+\.\d+\.\d+$/.test(board.firmware);
  const installed = lanFirmware.state?.installed || board?.firmware;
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
        {installed && <Text selectable variant="detail" tone="muted">Installed {installed}</Text>}
        {board && <Text variant="detail" tone="muted">PCB {board.pcb}</Text>}
        <Text selectable variant="detail" tone="muted">App {appBuild}</Text>
      </Card>
      <WifiFirmware busy={busy} />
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
        <Action label={`Install ${release.version} over Bluetooth`} off={busy || lanWorking} run={() => void install()} />
      )}
      {board?.install && !release && (
        <Action
          primary
          label={checking ? 'Checking…' : `${checkLabel} over Bluetooth`}
          off={checking}
          run={check}
        />
      )}
    </ScrollView>
  );
}

function WifiFirmware({ busy }: Readonly<{ busy: boolean }>) {
  const { lanFirmware: wifi } = use(MachineContext)!;
  const { state, offer, attempt } = wifi;
  const [sendingCheck, setSendingCheck] = useState(false);
  if (!wifi.connected && !attempt) return null;

  const messages = {
    sending: 'Sending your install request…',
    accepted: 'Install accepted. Waiting for machine status…',
    installing: 'The machine is installing the update.',
    restarting: 'Waiting for the machine to restart…',
    booted: `${attempt?.offer.version} booted. Boot confirmation is not available yet.`,
    installed: `${attempt?.offer.version} booted and the machine confirmed it.`,
    unconfirmed: 'Could not confirm the install. BrewPilot will check again without resending it.',
    failed: 'The update did not complete. Check the installed version before trying again.',
    declined: 'The machine rejected the install. Wait for a new offer before trying again.',
  };

  async function submit() {
    if (offer && !(await wifi.install(offer))) {
      Alert.alert('Install request not sent', 'The Wi-Fi offer or machine readiness changed. Check the current status before trying again.');
    }
  }

  async function requestCheck() {
    setSendingCheck(true);
    try {
      if (await wifi.check()) {
        Alert.alert('Check requested', 'The machine skips checks while busy or if it checked recently. Watch the Wi-Fi status for updates.');
      }
    } catch (error) {
      const unsupported = error instanceof FirmwareHttpError && error.status === 404;
      Alert.alert('Could not request a check', unsupported
        ? 'This firmware does not support manual checks over Wi-Fi.'
        : 'Check the Wi-Fi status before trying again.');
    } finally {
      setSendingCheck(false);
    }
  }

  return (
    <Card className="gap-3">
      <Text variant="headline">Install over Wi-Fi</Text>
      <Text variant="detail" tone="muted">The machine downloads the update using its own internet connection.</Text>
      <Text accessibilityLiveRegion="polite">{wifiStatus(wifi)}</Text>
      {offer && !!state?.summary && <Text selectable>{state.summary}</Text>}
      {attempt && <Text variant="detail" tone="muted">{messages[attempt.stage]}</Text>}
      {offer && (
        <Action primary label={`Install ${offer.version} over Wi-Fi`} off={busy} run={() => {
          Alert.alert(`Install ${offer.version} over Wi-Fi?`,
            'The machine will download this version and restart. Keep it powered on.', [
              { text: 'Cancel', style: 'cancel' },
              { text: 'Install over Wi-Fi', onPress: () => void submit() },
            ]);
        }} />
      )}
      {state && (
        <Action label={sendingCheck ? 'Requesting check…' : 'Check for updates over Wi-Fi'}
          off={busy || sendingCheck || state.phase !== 'idle' || attempt?.stage === 'sending' || attempt?.stage === 'accepted'}
          run={() => void requestCheck()} />
      )}
    </Card>
  );
}

function wifiStatus({ connected, unsupported, error, state, offer }: ReturnType<typeof useLanFirmware>) {
  if (!connected) return 'Waiting for the machine to reconnect over Wi-Fi.';
  if (unsupported) return 'This firmware does not support updates over Wi-Fi.';
  if (error) return error;
  if (!state) return 'Reading firmware status…';
  if (state.phase === 'checking') return 'The machine is checking for updates…';
  if (state.phase === 'installing') return state.percentage === null ? 'Installing…' : `Installing · ${state.percentage}%`;
  if (state.phase === 'restarting') return 'The machine is restarting…';
  if (offer) return `Available · ${offer.version}`;
  if (state.checkFailed) return 'The machine could not check for updates. You can use Bluetooth if it has no internet.';
  if (state.latest && state.latest !== state.installed) return `${state.latest} is not ready to install.`;
  return 'No compatible Wi-Fi update available.';
}
