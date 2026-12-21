import { use, useEffect, useRef, useState } from 'react';
import { ActivityIndicator, ScrollView, View } from 'react-native';
import { Host, TextInput } from '@expo/ui';
import { Canvas, Rect, RoundedRect } from '@shopify/react-native-skia';
import { router, Stack } from 'expo-router';
import { buttons, errorText, type programCommands } from '@/ble/protocol';
import { ScaleStatus } from '@/components/machine/scale-status';
import { Action } from '@/components/ui/action';
import { Card } from '@/components/ui/card';
import { Text } from '@/components/ui/text';
import { MachineContext } from '@/context/machine';
import { useLeaveGuard } from '@/hooks/use-leave-guard';
import { formatDose } from '@/lib/doses';
import { doneStep, learnedDose, programStep, programSteps, weightBar } from '@/lib/program-progress';
import { tenths } from '@/lib/shot-format';

// Each step of the shot: done, the one in progress, failed or still ahead.
function Steps({ step, busy, failed }: Readonly<{ step: number; busy: boolean; failed: boolean }>) {
  return (
    <Card className="gap-2">
      {programSteps.map((name, i) => {
        const done = i < step || (i === doneStep && step === doneStep && !failed);
        const current = i === step && !done;
        let mark = '○';
        if (done) mark = '✓';
        else if (current && failed) mark = '✕';
        return (
          <View key={name} className="min-h-6 flex-row items-center gap-3">
            <View className="w-5 items-center">
              {current && busy && !failed ? (
                <ActivityIndicator size="small" />
              ) : (
                <Text tone={(current && failed && 'error') || (done && 'live') || 'muted'}>{mark}</Text>
              )}
            </View>
            <Text
              className={current ? 'font-semibold' : undefined}
              tone={(current && failed && 'error') || (done || current ? 'text' : 'muted')}
            >
              {name}
            </Text>
          </View>
        );
      })}
    </Card>
  );
}

// Skia cannot draw platform colors; these match the chart's weight and flow colors.
const cupColor = '#0A84FF';
const dripColor = '#30D158';
const trackColor = '#8E8E9340';
const markColor = '#8E8E93';

// One bar for the pour and the drip: the cup up to the target, then the drip past it.
function WeightBar({ grams, target }: Readonly<{ grams: number | null; target: number }>) {
  const [width, setWidth] = useState(0);
  const height = 16;
  const bar = weightBar(grams === null ? null : grams * 10, target);
  return (
    <View
      accessible
      accessibilityLabel={`${grams === null ? 'No weight' : `${grams.toFixed(1)} grams`} of ${tenths(target)}`}
      className="h-4"
      onLayout={(e) => setWidth(e.nativeEvent.layout.width)}
    >
      {width > 0 && (
        <Canvas style={{ width, height }}>
          <RoundedRect x={0} y={4} width={width} height={8} r={4} color={trackColor} />
          <RoundedRect x={0} y={4} width={bar.fill * width} height={8} r={4} color={cupColor} />
          <Rect x={bar.fill * width} y={4} width={bar.drip * width} height={8} color={dripColor} />
          <Rect x={bar.target * width - 1} y={0} width={2} height={height} color={markColor} />
        </Canvas>
      )}
    </View>
  );
}

// One weighed shot teaches a dose key its flow meter pulses. Nothing here is a saved setting.
export default function ProgramByWeight() {
  const session = use(MachineContext)!;
  const balance = session.balance!;
  const state = balance.programState;
  const [value, setValue] = useState('36.0');
  const [armed, setArmed] = useState<number>();
  const [sending, setSending] = useState(false);
  const [error, setError] = useState('');
  const shot = state === 'running' || state === 'saving';
  useLeaveGuard(false, shot);
  const progress = programStep(state, balance.phase);
  // The machine lets go of the scale after the drip, so keep its last weight, the step a
  // failure ended on and the doses from before the shot for the summary.
  const [last, setLast] = useState<number | null>(null);
  // -1 until a dose key starts the shot.
  const [reached, setReached] = useState(-1);
  const [before, setBefore] = useState<number[]>();
  const [group, setGroup] = useState(0);
  const live = balance.link === 3 && !balance.monitorLost ? balance.grams : null;
  const shown = live ?? last;
  // Derived from the previous render, as React recommends instead of an effect.
  if (shot && live !== null && live !== last) setLast(live);
  if (shot && balance.owner && balance.owner !== group) setGroup(balance.owner);
  if (shot && progress.step !== reached) setReached(progress.step);
  const latest = useRef(balance);
  useEffect(() => {
    latest.current = balance;
  });

  const target = /^\d{1,3}([.,]\d)?$/.test(value)
    ? Math.round(Number(value.replace(',', '.')) * 10)
    : 0;
  const invalid = target < 10 || target > 1000;

  const ready = state === 'armed' && armed === target;

  // Editing the field never changes the target already armed on the machine.
  function hint() {
    if (ready)
      return `Ready for ${tenths(target)} g. Place the cup on the scale, then press the dose key you want to program.`;
    const validation = 'Enter 1.0 to 100.0 g with at most one decimal.';
    if (state === 'armed') {
      const active = armed === undefined ? 'the previous weight' : `${tenths(armed)} g`;
      return `Still armed for ${active}. ${invalid ? validation : 'Tap Arm to switch to this weight.'}`;
    }
    return invalid ? validation : 'Not armed yet. Tap Arm to program the next dose key. Until then, dose keys work as usual.';
  }

  function label() {
    if (ready) return `Armed for ${tenths(target)} g`;
    return invalid ? 'Arm' : `Arm for ${tenths(target)} g`;
  }

  async function send(command: keyof typeof programCommands, grams?: number) {
    setSending(true);
    setError('');
    try {
      await latest.current.program!(command, grams);
      return true;
    } catch (e) {
      setError(errorText(e, 'Not confirmed. Check Bluetooth pairing.'));
      return false;
    } finally {
      setSending(false);
    }
  }

  useEffect(() => {
    const initial = latest.current.programState;
    if (initial !== 'running' && initial !== 'saving') void send('open');
    // Leaving before a dose key was pressed ends the session and releases the scale.
    // end() queues behind a write still in flight and checks the machine's own state.
    return () => {
      void latest.current.end().catch(() => {});
    };
    // Runs once per visit; send reads the latest session through the ref.
  }, []);

  async function arm() {
    if (await send('arm', target)) {
      setArmed(target);
      setLast(null);
      setReached(-1);
      setGroup(0);
      setBefore(session.dosing?.pulses);
    }
  }

  const finished = state === 'saved' || state === 'failed';
  const learned =
    state === 'saved' && before && session.dosing ? learnedDose(before, session.dosing.pulses) : undefined;
  const perLitre = (group && session.dosing?.perLitre[group - 1]) || null;
  const dose = (pulses: number) =>
    perLitre ? `${formatDose(pulses, perLitre)} ml` : `${pulses} pulses`;

  // Where the shot stopped narrows down why the machine kept the old dose.
  function failure() {
    if (reached < 1) return 'Two minutes passed without a dose key, or the session was canceled.';
    if (reached === 1) return 'The scale did not read zero within three seconds after the tare, or STOP was pressed.';
    if (reached === 2) return 'STOP was pressed, the scale stopped reporting, the cup was lifted or the weight jumped.';
    if (reached === 3)
      return 'The cup was lifted, more than 5 g dripped in after the stop, the scale stopped reporting or no flow was measured near the target.';
    return 'The machine could not write the dose.';
  }

  function stepHint() {
    if (progress.step === 1) return 'Taring the scale…';
    if (progress.step === 2)
      return `${armed === undefined ? 'Pouring.' : `Stops at ${tenths(armed)} g.`} Press STOP to cancel.`;
    if (progress.step === 3) return 'Measuring drip. Keep the cup on the scale.';
    return 'Writing the dose to the machine…';
  }

  const connected = balance.link === 3 && !balance.monitorLost;
  return (
    <ScrollView
      contentInsetAdjustmentBehavior="automatic"
      automaticallyAdjustKeyboardInsets
      keyboardDismissMode="on-drag"
      keyboardShouldPersistTaps="handled"
      contentContainerClassName="gap-4 px-4 py-4 ios:px-5"
    >
      <Stack.Screen options={{ headerBackVisible: !shot, gestureEnabled: !shot }} />
      <ScaleStatus balance={balance} starting={state === 'idle'} last={finished ? last : null} />
      {state !== 'idle' && state !== 'open' && (
        <Steps
          step={state === 'failed' ? Math.max(1, reached) : progress.step}
          busy={progress.busy}
          failed={state === 'failed'}
        />
      )}

      {(state === 'open' || state === 'armed') && !connected && (
        <Text variant="detail" tone="muted">
          Turn on an Acaia, Bookoo or Felicita Arc near the machine, set it to grams and disconnect
          it from other apps.
        </Text>
      )}

      {(state === 'open' || state === 'armed') && connected && (
        <Card className="gap-3">
          <Text className="font-medium">Target weight (g)</Text>
          <View className="min-h-12 justify-center rounded-xl bg-page">
            <Host matchContents={{ vertical: true }} style={{ width: '100%' }}>
              <TextInput
                textAlign="center"
                accessibilityLabel="Target weight in grams"
                keyboardType="decimal-pad"
                editable={!sending}
                selectTextOnFocus
                defaultValue={value}
                onChangeText={setValue}
              />
            </Host>
          </View>
          <Text variant="detail" tone={invalid ? 'error' : 'muted'}>
            {hint()}
          </Text>
          {state === 'armed' && (
            <Text variant="detail" tone="muted">
              Disarms after two minutes without a dose key.
            </Text>
          )}
          <Action
            primary
            label={label()}
            off={sending || invalid || ready}
            run={() => void arm()}
          />
        </Card>
      )}

      {shot && (
        <Card className="gap-3">
          <View className="flex-row items-baseline justify-between">
            <Text className="font-medium">{programSteps[progress.step]}</Text>
            <Text variant="title" className="font-semibold tabular-nums">
              {shown === null ? '– g' : `${shown.toFixed(1)} g`}
            </Text>
          </View>
          {armed !== undefined && <WeightBar grams={shown} target={armed} />}
          <Text variant="detail" tone="muted">
            {stepHint()}
          </Text>
        </Card>
      )}

      {state === 'saved' && (
        <Card className="gap-2">
          <Text className="font-medium">Dose saved</Text>
          {armed !== undefined && last !== null && (
            <>
              <WeightBar grams={last} target={armed} />
              <Text variant="detail">
                {`Target ${tenths(armed)} g · Final ${last.toFixed(1)} g · Drip ${Math.max(0, last - armed / 10).toFixed(1)} g`}
              </Text>
            </>
          )}
          {learned && (
            <Text variant="detail">
              {`${buttons[learned.key]}: ${dose(learned.before)} → ${dose(learned.after)}`}
            </Text>
          )}
          <Text variant="detail" tone="muted">
            In volumetric mode, this key now pours the saved amount using the flow meter.
          </Text>
        </Card>
      )}

      {state === 'failed' && (
        <Card className="gap-2">
          <Text className="font-medium" tone="error">
            Not saved
          </Text>
          <Text variant="detail" tone="muted">
            {`${failure()} The key keeps its previous amount.`}
          </Text>
        </Card>
      )}

      {!!error && (
        <Text accessibilityRole="alert" tone="error">
          {error}
        </Text>
      )}

      {finished && (
        <>
          <Action primary label="Done" run={() => router.back()} />
          <Action label="Program another dose" off={sending} run={() => void send('open')} />
        </>
      )}
    </ScrollView>
  );
}
