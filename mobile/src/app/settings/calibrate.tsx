import { use, useEffect, useRef, useState } from 'react';
import { ScrollView } from 'react-native';
import { router, Stack, useLocalSearchParams } from 'expo-router';
import { errorText } from '@/ble/protocol';
import { ScaleStatus } from '@/components/machine/scale-status';
import { ShotChart } from '@/components/shot-chart';
import { Action } from '@/components/ui/action';
import { Card } from '@/components/ui/card';
import { Text } from '@/components/ui/text';
import { MachineContext } from '@/context/machine';
import { useLeaveGuard } from '@/hooks/use-leave-guard';
import type { Sample } from '@/lib/shots';

// Keep the curve after the valve closes, when telemetry resets the pulse counter.
function CalibrationChart({ group, running }: Readonly<{ group: number; running: boolean }>) {
  const { snapshot, balance } = use(MachineContext)!;
  const meter = snapshot?.groups[group - 1];
  const [curve, setCurve] = useState<Sample[]>([]);
  const start = useRef<number | null>(null);
  const grams = balance?.monitorLost ? null : balance?.grams ?? null;
  const pouring = running && meter?.extracting && !meter.cycle;
  const pulses = meter?.pulses ?? 0;
  useEffect(() => {
    if (!pouring) return;
    const now = Date.now();
    start.current ??= now;
    const point = { t: now - start.current, grams, pulses };
    setCurve((previous) => [...previous, point]);
  }, [pouring, grams, pulses]);

  if (!curve.length) return null;
  return (
    <Card className="gap-3">
      <Text className="font-medium">Flow meter · Group {group}</Text>
      <ShotChart curve={curve} calibration />
    </Card>
  );
}

// One guided calibration run. Like program by weight, the app arms and the user starts the water.
export default function Calibrate() {
  const group = Number(useLocalSearchParams<{ group: string }>().group);
  const session = use(MachineContext)!;
  const dosing = session.dosing;
  const state = dosing && dosing.group === group ? dosing.calibration : 'idle';
  const monitorLost = !dosing || session.balance?.monitorLost !== false;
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
      if (!latest.current) throw new Error('Machine activity unavailable');
      await latest.current.calibrate(command, group);
    } catch (e) {
      setError(command === 'cancel'
        ? 'Cancel not confirmed. If water is still running, press STOP on the machine.'
        : errorText(e, 'Not confirmed. Check your connection to the machine.'));
    } finally {
      setSending(false);
    }
  }

  // Leaving an armed session ends it, so the next Continuous press pours a normal shot.
  // end() queues behind a write still in flight and checks the machine's own state.
  useEffect(
    () => () => {
      void latest.current?.end(group).catch(() => {});
    },
    [group],
  );

  const perLitre = dosing?.perLitre[group - 1];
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
      <ScaleStatus balance={session.balance} />

      {monitorLost && (
        <Card className="gap-3">
          <Text className="font-medium">Calibration status unavailable</Text>
          <Text variant="detail" accessibilityRole="alert">
            Do not press Continuous. If water is running, press STOP on the machine.
          </Text>
          {(state === 'armed' || state === 'running') && (
            <Action label="Cancel" off={sending} run={() => void send('cancel')} />
          )}
        </Card>
      )}

      {!monitorLost && state === 'idle' && (
        <Card className="gap-3">
          <Text className="font-medium">Before you start</Text>
          <Text variant="detail" tone="muted">
            {`1. Remove the portafilter from group ${group}.\n2. Place a bowl that holds at least 300 ml on the scale under the group.\n3. Tap Start.`}
          </Text>
          <Text variant="detail" tone="muted">
            The machine runs 200 ml of water and saves the result. Pressing
            Continuous again stops it. The current calibration is{' '}
            {perLitre ? `${perLitre} pulses per litre` : 'not set'}.
          </Text>
          <Action primary label="Start" off={sending} run={() => void send('arm')} />
        </Card>
      )}

      {!monitorLost && state === 'armed' && (
        <Card className="gap-3">
          <Text className="font-medium">Press Continuous on group {group}</Text>
          <Text variant="detail" tone="muted">
            You have two minutes to start the calibration.
          </Text>
          <Action label="Cancel" off={sending} run={() => void send('cancel')} />
        </Card>
      )}

      {!monitorLost && flowing && (
        <Card className="gap-3">
          <Text className="font-medium">
            {state === 'settling' ? 'Waiting for a steady weight…' : 'Running water to 200 g…'}
          </Text>
          {state === 'running' && (
            <>
              <Text variant="detail" tone="muted">Press Continuous again to stop.</Text>
              <Action label="Cancel" off={sending} run={() => void send('cancel')} />
            </>
          )}
        </Card>
      )}

      {!monitorLost && state === 'saved' && (
        <Card className="gap-2">
          <Text className="font-medium">Calibration saved</Text>
          <Text variant="detail" tone="muted">
            {perLitre
              ? `Group ${group} counts ${perLitre} pulses per litre (${(1000 / perLitre).toFixed(3)} ml per pulse).`
              : 'The machine saved the result.'}
          </Text>
        </Card>
      )}

      {!monitorLost && state === 'failed' && (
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

      {state !== 'idle' && state !== 'armed' && (
        <CalibrationChart key={group} group={group} running={state === 'running'} />
      )}

      {!!error && (
        <Text accessibilityRole="alert" tone="error">
          {error}
        </Text>
      )}

      {!monitorLost && (state === 'saved' || state === 'failed') && (
        <>
          <Action primary label="Done" run={() => router.back()} />
          <Action label="Calibrate again" off={sending} run={() => void send('arm')} />
        </>
      )}
    </ScrollView>
  );
}
