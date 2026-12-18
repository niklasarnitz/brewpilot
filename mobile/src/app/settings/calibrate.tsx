import { use, useEffect, useRef, useState } from 'react';
import { ScrollView, View } from 'react-native';
import { router, Stack, useLocalSearchParams } from 'expo-router';
import { scaleLinks } from '@/ble/protocol';
import { Action } from '@/components/ui/action';
import { Card } from '@/components/ui/card';
import { Text } from '@/components/ui/text';
import { MachineContext } from '@/context/machine';
import { useLeaveGuard } from '@/hooks/use-leave-guard';

// One guided calibration run. Like program by weight, the app arms and the user starts the water.
export default function Calibrate() {
  const group = Number(useLocalSearchParams<{ group: string }>().group);
  const session = use(MachineContext)!;
  const dosing = session.dosing!;
  const balance = session.balance;
  const mine = dosing.group === group;
  const state = mine ? dosing.calibration : 'idle';
  const [sending, setSending] = useState(false);
  const [error, setError] = useState('');
  const flowing = state === 'running' || state === 'settling';
  useLeaveGuard(false, flowing);
  const latest = useRef(dosing);
  useEffect(() => {
    latest.current = dosing;
  });

  async function send(command: 'cancel' | 'arm') {
    setSending(true);
    setError('');
    try {
      await latest.current.calibrate(command, command === 'arm' ? group : latest.current.group);
    } catch (e) {
      setError(
        e instanceof Error && !('errorCode' in e)
          ? e.message
          : 'Not confirmed. Check Bluetooth pairing.',
      );
    } finally {
      setSending(false);
    }
  }

  // Leaving an armed session ends it, so the next Continuous press pours a normal shot.
  useEffect(
    () => () => {
      const current = latest.current;
      if (current.calibration === 'armed' && current.group === group)
        void current.calibrate('cancel', group).catch(() => {});
    },
    [group],
  );

  const perLitre = dosing.perLitre[group - 1];
  return (
    <ScrollView
      contentInsetAdjustmentBehavior="automatic"
      contentContainerClassName="gap-4 px-4 py-4 ios:px-5"
    >
      <Stack.Screen
        options={{
          title: `Calibrate group ${group}`,
          headerBackVisible: !flowing,
          gestureEnabled: !flowing,
        }}
      />
      <Card className="flex-row flex-wrap items-center gap-3">
        <View className="flex-1 gap-1">
          <Text variant="detail" tone={balance?.link === 4 ? 'error' : 'muted'}>
            Scale
          </Text>
          <Text>
            {!balance || balance.monitorLost ? 'Updates unavailable' : scaleLinks[balance.link]}
          </Text>
        </View>
        {balance?.grams != null && (
          <Text variant="title" className="font-semibold tabular-nums">
            {balance.grams.toFixed(1)} g
          </Text>
        )}
      </Card>

      {state === 'idle' && (
        <Card className="gap-3">
          <Text className="font-medium">Before you start</Text>
          <Text variant="detail" tone="muted">
            {`1. Remove the portafilter from group ${group}.\n2. Put a bowl that holds at least 300 ml on the Bluetooth scale under the group.\n3. Tap Start, then press Continuous on group ${group}.`}
          </Text>
          <Text variant="detail" tone="muted">
            The machine tares the scale, runs 200 ml of water and saves the result. Pressing
            Continuous again stops it. The current calibration is{' '}
            {perLitre ? `${perLitre} pulses per litre` : 'not set'}.
          </Text>
          <Action primary label="Start" off={sending} run={() => void send('arm')} />
        </Card>
      )}

      {state === 'armed' && (
        <Card className="gap-3">
          <Text className="font-medium">Press Continuous on group {group}</Text>
          <Text variant="detail" tone="muted">
            The portafilter is out and the empty bowl is on the scale. The machine waits two minutes
            for the key.
          </Text>
          <Action label="Cancel" off={sending} run={() => void send('cancel')} />
        </Card>
      )}

      {flowing && (
        <Card className="gap-3">
          <Text className="font-medium">
            {state === 'settling' ? 'Waiting for a steady weight…' : 'Running water to 200 g…'}
          </Text>
          <Text variant="detail" tone="muted">
            Do not touch the bowl. Press Continuous on the machine to stop.
          </Text>
          <Action label="Cancel" off={sending} run={() => void send('cancel')} />
        </Card>
      )}

      {state === 'saved' && (
        <Card className="gap-2">
          <Text className="font-medium">Calibration saved</Text>
          <Text variant="detail" tone="muted">
            {perLitre
              ? `Group ${group} counts ${perLitre} pulses per litre (${(1000 / perLitre).toFixed(3)} ml per pulse).`
              : 'The machine saved the result.'}
          </Text>
        </Card>
      )}

      {state === 'failed' && (
        <Card className="gap-2">
          <Text className="font-medium" tone="error">
            Not saved
          </Text>
          <Text variant="detail" tone="muted">
            The run was stopped, the scale dropped out, or two minutes passed without Continuous.
            The group keeps its previous calibration.
          </Text>
        </Card>
      )}

      {!!error && (
        <Text accessibilityRole="alert" tone="error">
          {error}
        </Text>
      )}

      {(state === 'saved' || state === 'failed') && (
        <>
          <Action primary label="Done" run={() => router.back()} />
          <Action label="Calibrate again" off={sending} run={() => void send('arm')} />
        </>
      )}
    </ScrollView>
  );
}
