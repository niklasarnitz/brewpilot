import { use, useEffect, useRef, useState } from 'react';
import { ActivityIndicator, View } from 'react-native';
import { Canvas, Group, Rect, RoundedRect, rect, rrect } from '@shopify/react-native-skia';
import { router, Stack } from 'expo-router';
import { machineCommands, type MachineSettings } from '@/ble/machine-settings';
import { buttons, errorText } from '@/ble/protocol';
import { ScaleStatus } from '@/components/machine/scale-status';
import { Action } from '@/components/ui/action';
import { Card } from '@/components/ui/card';
import { Field } from '@/components/ui/field';
import { SettingsScroll } from '@/components/ui/settings-scroll';
import { Text } from '@/components/ui/text';
import { MachineContext, supportsCommands, type Session } from '@/context/machine';
import { useLeaveGuard } from '@/hooks/use-leave-guard';
import { isBusy } from '@/lib/activities';
import { weighedTenths } from '@/lib/doses';
import {
  canArmWeight, closesAt, doneStep, endWeightLearning, learnedDose, programFailure, programStep,
  programSteps, shotCorrection, supportsWeightLearning, weightBar,
} from '@/lib/program-progress';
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

// One bar for the pour and the drip: the cup until the valve closes, then the drip up to and past the target.
function WeightBar({ grams, target }: Readonly<{ grams: number | null; target: number }>) {
  const [width, setWidth] = useState(0);
  const height = 16;
  const bar = weightBar(grams === null ? null : grams * 10, target);
  const weight = grams === null ? 'No weight' : `${grams.toFixed(1)} grams`;
  return (
    <View
      accessible
      accessibilityLabel={`${weight} of ${tenths(target)}`}
      className="h-4"
      onLayout={(e) => setWidth(e.nativeEvent.layout.width)}
    >
      {width > 0 && (
        <Canvas style={{ width, height }}>
          <RoundedRect x={0} y={4} width={width} height={8} r={4} color={trackColor} />
          <Group clip={rrect(rect(0, 4, width, 8), 4, 4)}>
            {/* A shape as long as the track, ending at the weight, rounds the end at any length. */}
            <Group clip={rrect(rect((bar.fill + bar.drip - 1) * width, 4, width, 8), 4, 4)}>
              <Rect x={0} y={4} width={bar.fill * width} height={8} color={cupColor} />
              <Rect x={bar.fill * width} y={4} width={bar.drip * width} height={8} color={dripColor} />
            </Group>
          </Group>
          <Rect x={bar.target * width - 1} y={0} width={2} height={height} color={markColor} />
        </Canvas>
      )}
    </View>
  );
}

type Baseline = { settings: MachineSettings; request: Session['request'] };

// Compares the settings from before arming with a fresh read to name the key and its new amount.
function SavedDose({ armed, last, baseline, request }: Readonly<{
  armed?: number;
  last: number | null;
  baseline?: Baseline;
  request: Session['request'];
}>) {
  const [result, setResult] = useState<{ dose?: ReturnType<typeof learnedDose> }>();
  useEffect(() => {
    if (!baseline || baseline.request !== request) return;
    let active = true;
    void machineCommands(request).settings().then(
      (settings) => { if (active) setResult({ dose: learnedDose(baseline.settings, settings) }); },
      () => { if (active) setResult({}); },
    );
    return () => { active = false; };
  }, [baseline, request]);

  const dose = result?.dose;
  const final = last === null ? undefined : Math.round(last * 10);
  const reading = !result && baseline?.request === request;
  return (
    <Card className="gap-2">
      <Text className="font-medium">{dose?.title ?? 'Dose saved'}</Text>
      {dose && <Text variant="detail">{dose.change}</Text>}
      {armed !== undefined && last !== null && (
        <>
          <WeightBar grams={last} target={armed} />
          <Text variant="detail">
            {`Target ${tenths(armed)} g · Final ${last.toFixed(1)} g · Drip ${Math.max(0, last - closesAt(armed) / 10).toFixed(1)} g`}
          </Text>
          {final !== undefined && Math.abs(final - armed) >= 5 && (
            <Text variant="detail">
              {(dose && shotCorrection(dose, final)) ??
                `This shot ended at ${tenths(final)} g, so the saved amount was corrected to ${tenths(armed)} g.`}
            </Text>
          )}
        </>
      )}
      {!dose && (
        <Text variant="detail" tone="muted">
          {reading ? 'Reading the saved dose…' : 'Check Dose settings for the saved amount.'}
        </Text>
      )}
    </Card>
  );
}

function TargetWeight({ value, onChange, remembered, armed, armedOnMachine, connected, sending, blocked, arm }: Readonly<{
  value: string;
  onChange: (value: string) => void;
  remembered: { label: string; value: string }[];
  armed?: number;
  armedOnMachine: boolean;
  connected: boolean;
  sending: boolean;
  blocked: boolean;
  arm: (target: number) => void;
}>) {
  const target = /^\d{1,3}([.,]\d)?$/.test(value)
    ? Math.round(Number(value.replace(',', '.')) * 10)
    : 0;
  const invalid = target < 10 || target > 1000;
  const ready = armedOnMachine && armed === target;
  // The field is uncontrolled, so a remembered weight remounts it.
  const [fills, setFills] = useState(0);

  // Editing the field never changes the target already armed on the machine.
  function hint() {
    if (ready)
      return `Ready for ${tenths(target)} g. Place the cup on the scale, then press the dose key you want to program.`;
    const validation = 'Enter 1.0 to 100.0 g with at most one decimal.';
    if (armedOnMachine) {
      const active = armed === undefined ? 'the previous weight' : `${tenths(armed)} g`;
      return `Still armed for ${active}. ${invalid ? validation : 'Tap Arm to switch to this weight.'}`;
    }
    return invalid ? validation : 'Not armed yet. Tap Arm to program the next dose key. Until then, dose keys work as usual.';
  }

  function label() {
    if (ready) return `Armed for ${tenths(target)} g`;
    return invalid ? 'Arm' : `Arm for ${tenths(target)} g`;
  }

  if (!connected) return (
    <Text variant="detail" tone="muted">
      Turn on an Acaia, Bookoo or Felicita Arc near the machine, set it to grams and disconnect
      it from other apps.
    </Text>
  );
  return (
    <Card className="gap-3">
      <Text className="font-medium">Target weight (g)</Text>
      <Field
        key={fills}
        textAlign="center"
        accessibilityLabel="Target weight in grams"
        keyboardType="decimal-pad"
        editable={!sending}
        selectTextOnFocus
        defaultValue={value}
        onChangeText={onChange}
      />
      {remembered.map((option, i) => (
        <Action key={i} label={option.label} off={sending}
          run={() => { onChange(option.value); setFills((count) => count + 1); }} />
      ))}
      <Text variant="detail" tone={invalid ? 'error' : 'muted'}>{hint()}</Text>
      {armedOnMachine && (
        <Text variant="detail" tone="muted">Disarms after two minutes without a dose key.</Text>
      )}
      <Action primary label={label()} off={blocked || sending || invalid || ready} run={() => arm(target)} />
    </Card>
  );
}

// One weighed shot teaches a dose key its pulses or valve-open time.
export default function ProgramByWeight() {
  const session = use(MachineContext)!;
  const balance = session.balance;
  const state = balance?.programState ?? 'idle';
  const supported = supportsWeightLearning(balance?.mode ?? -1, !!balance?.program, supportsCommands(session));
  // The snapshot reports keypad programming only. Opening a scale session does not make it busy.
  const blocked = !supported || !!balance?.monitorLost || isBusy(session);
  const [value, setValue] = useState('36.0');
  const [armed, setArmed] = useState<number>();
  const [sending, setSending] = useState(false);
  const [error, setError] = useState('');
  const shot = state === 'running' || state === 'saving';
  useLeaveGuard(false, shot);
  const progress = programStep(state, balance?.phase);
  // The machine lets go of the scale after the drip, so keep its last weight, the step a
  // failure ended on and the dose settings from before the shot for the summary.
  const [last, setLast] = useState<number | null>(null);
  // -1 until a dose key starts the shot.
  const [reached, setReached] = useState(-1);
  const [baseline, setBaseline] = useState<Baseline>();
  const timed = baseline?.settings.mode === 2;
  const connected = balance?.link === 3 && !balance.monitorLost;
  const live = connected ? balance.grams : null;
  const shown = live ?? last;
  // Derived from the previous render, as React recommends instead of an effect.
  if (shot && live !== null && live !== last) setLast(live);
  if (shot && progress.step !== reached) setReached(progress.step);
  const latest = useRef({ session, blocked });
  const mounted = useRef(false);
  const inFlight = useRef(false);
  const owner = useRef(session.machineId);
  useEffect(() => {
    latest.current = { session, blocked };
  });

  async function send(command: 'open' | 'arm' | 'cancel', targetTenths?: number) {
    const current = latest.current;
    const { balance, request, machineId } = current.session;
    const arming = command === 'arm';
    const canceling = command === 'cancel';
    const cancelWarning = 'Cancel not confirmed. If water is still running, press STOP on the machine.';
    if (inFlight.current) return;
    if (!machineId || owner.current !== machineId || !balance?.program || !supportsCommands(current.session)) {
      if (canceling) setError(cancelWarning);
      return;
    }
    if (!canceling && current.blocked) return;
    if (arming && !canArmWeight(balance, false)) return;
    const sameConnection = () => mounted.current && latest.current.session.request === request &&
      latest.current.session.balance?.program === balance.program;
    inFlight.current = true;
    setSending(true);
    setError('');
    try {
      const settings = arming ? await machineCommands(request).settings() : undefined;
      if (!sameConnection()) return;
      const { session: live, blocked } = latest.current;
      if (settings && settings.doseState !== 'loaded') throw new Error('Dose settings are unavailable.');
      if (settings && (settings.mode !== live.balance?.mode || !canArmWeight(live.balance, blocked))) {
        throw new Error('The machine or scale changed. Wait until it is ready and try again.');
      }
      await balance.program(command, targetTenths);
      if (!sameConnection() || canceling) return;
      if (arming) {
        setArmed(targetTenths);
        setLast(null);
        setReached(-1);
      }
      setBaseline(settings && { settings, request });
    } catch (e) {
      setError(canceling
        ? cancelWarning
        : errorText(e, 'Not confirmed. Check your connection to the machine.'));
    } finally {
      inFlight.current = false;
      setSending(false);
    }
  }

  useEffect(() => {
    mounted.current = true;
    const machineId = owner.current;
    const initial = latest.current.session.balance?.programState;
    if (initial !== 'running' && initial !== 'saving') void send('open');
    // Leaving before a dose key was pressed ends the session and releases the scale.
    // end() queues behind a write still in flight and checks the machine's own state.
    return () => {
      mounted.current = false;
      void endWeightLearning(machineId, latest.current.session)?.catch(() => {});
    };
    // Runs once per visit; send reads the latest session through the ref.
  }, []);

  const finished = state === 'saved' || state === 'failed';
  // Doses taught by weight, offered as targets while the user picks one. Opening again after a
  // shot reads them again; a failed read offers none.
  const choosing = state === 'open' || state === 'armed';
  const [settings, setSettings] = useState<MachineSettings>();
  useEffect(() => {
    if (!choosing) return;
    let active = true;
    void machineCommands(session.request).settings().then(
      (data) => { if (active) setSettings(data); },
      () => { if (active) setSettings(undefined); },
    );
    return () => {
      active = false;
      setSettings(undefined);
    };
  }, [choosing, session.request]);
  const remembered = settings?.doseState === 'loaded' ? settings.weighed.flatMap((weighed, i) => {
    const weight = Math.round(weighedTenths(weighed, settings.targets[i]) ?? 0);
    if (weight < 10 || weight > 1000) return [];
    return [{ label: `${settings.names[i].trim() || buttons[i]} · ${tenths(weight)} g`, value: tenths(weight) }];
  }) : [];

  function stepHint() {
    if (progress.step === 1) return 'Taring the scale…';
    if (progress.step === 2) {
      const pouring = armed === undefined ? 'Pouring.'
        : `Closes at ${tenths(closesAt(armed))} g; the drip carries it to about ${tenths(armed)} g.`;
      return `${pouring} Tap Cancel or press STOP on the machine.`;
    }
    if (progress.step === 3) return 'Measuring drip. Keep the cup on the scale.';
    return 'Writing the dose to the machine…';
  }

  return (
    <SettingsScroll form>
      <Stack.Screen options={{ headerBackVisible: !shot, gestureEnabled: !shot }} />
      <ScaleStatus balance={balance} starting={state === 'idle' && sending} last={finished ? last : null} />
      {!shot && !supported && (
        <Text variant="detail" tone="muted">Program by weight requires a compatible dose mode and a connection to the machine.</Text>
      )}
      {!shot && supported && blocked && (
        <Text variant="detail" tone="muted">Wait until the machine is connected and idle.</Text>
      )}
      {state === 'idle' && supported && !sending && (
        <Action label="Open program by weight" off={blocked} run={() => void send('open')} />
      )}
      {state !== 'idle' && state !== 'open' && (
        <Steps
          step={state === 'failed' ? Math.max(1, reached) : progress.step}
          busy={progress.busy}
          failed={state === 'failed'}
        />
      )}

      {(state === 'open' || state === 'armed') && (
        <TargetWeight value={value} onChange={setValue} remembered={remembered} armed={armed} armedOnMachine={state === 'armed'}
          connected={connected} sending={sending} blocked={!canArmWeight(balance, blocked)}
          arm={(target) => void send('arm', target)} />
      )}
      {state === 'armed' && <Action label="Cancel" off={sending} run={() => void send('cancel')} />}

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
          {state === 'running' && <Action label="Cancel" off={sending} run={() => void send('cancel')} />}
        </Card>
      )}

      {state === 'saved' && (
        <SavedDose armed={armed} last={last} baseline={baseline} request={session.request} />
      )}

      {state === 'failed' && (
        <Card className="gap-2">
          <Text className="font-medium" tone="error">
            {timed && reached === 4 ? 'Save not confirmed' : 'Not saved'}
          </Text>
          <Text variant="detail" tone="muted">
            {programFailure(reached, timed)}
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
          <Action label="Program another dose" off={blocked || sending} run={() => void send('open')} />
        </>
      )}
    </SettingsScroll>
  );
}
