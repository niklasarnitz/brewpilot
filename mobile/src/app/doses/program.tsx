import { router, Stack, useFocusEffect, usePreventRemove } from 'expo-router';
import { useCallback, useEffect, useRef, useState } from 'react';
import { AppState, Pressable, View } from 'react-native';
import { machineCommands, parseTarget } from '@/ble/machine-settings';
import { errorText, hasTwoGroups } from '@/ble/protocol';
import { DoseName } from '@/components/dose-name';
import { ScaleStatus } from '@/components/machine/scale-status';
import { Action } from '@/components/ui/action';
import { BlockHint } from '@/components/ui/block-hint';
import { Card } from '@/components/ui/card';
import { Column } from '@/components/ui/column';
import { NumberField } from '@/components/ui/field';
import { Notice } from '@/components/ui/notice';
import { ProgressBar } from '@/components/ui/progress-bar';
import { SettingsScroll } from '@/components/ui/settings-scroll';
import { Text } from '@/components/ui/text';
import { type Session, supportsCommands, useSession } from '@/context/machine';
import { armBlock } from '@/lib/activities';
import { doseName, spokenDose, weighedTenths } from '@/lib/doses';
import { tenths } from '@/lib/format';
import { MachineCommandRejected, UncertainMachineWrite } from '@/lib/machine-commands';
import { holdScale } from '@/lib/open-scale';
import {
  armRun, canArmWeight, closesAt, doneStep, followRun, isProgramShot, learnedDose, notInBrewByWeight,
  programFailure, type ProgramRun, programStep, programSteps, shotCorrection, startRun, supportsWeightLearning,
} from '@/lib/program-progress';
import { programScales } from '@/lib/scales';

// Each step of the shot: done, the one in progress, failed or still ahead.
function Steps({ step, busy, failed }: Readonly<{ busy: boolean; failed: boolean; step: number }>) {
  return (
    <Card>
      <Column spacing="small">
        {programSteps.map((name, i) => {
          const done = i < step || (i === doneStep && step === doneStep && !failed);
          const current = i === step && !done;
          let mark = '○';
          if (done) mark = '✓';
          else if (current && failed) mark = '✕';
          else if (current && busy) mark = '●';
          return (
            <View key={name} className="min-h-6 flex-row items-center gap-3">
              <View className="w-5 items-center">
                <Text tone={(current && failed && 'error') || (done && 'live') || 'muted'}>{mark}</Text>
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
      </Column>
    </Card>
  );
}

// One bar for the shot and the drip: the cup until the valve closes, then the drip up to and past the target.
function WeightBar({ grams, target }: Readonly<{ grams: number | null; target: number }>) {
  const weight = grams === null ? 'No weight' : `${grams.toFixed(1)} grams`;
  return (
    <ProgressBar amount={grams === null ? null : grams * 10} closed={closesAt(target)} label={`${weight} of ${tenths(target)}`}
      target={target} />
  );
}

function SessionScale({ balance, starting }: Readonly<{ balance: Session['balance']; starting: boolean }>) {
  const { snapshot, check } = useSession();
  const { readings, missing } = programScales(balance, {
    twoGroups: hasTwoGroups(snapshot), separate: check.assignments && !!check.assignments.secondary, starting,
  });
  return (
    <Card className="gap-3">
      <Column>
        {readings.map(({ name, ...reading }) => (
          <View key={name ?? 'scale'}>
            {name && <Text className="font-medium">{name}</Text>}
            <ScaleStatus {...reading} />
          </View>
        ))}
      </Column>
      {missing && !isProgramShot(balance?.programState) && <Text tone="muted" variant="detail">{missing}</Text>}
    </Card>
  );
}

// Shows the scale while the page is in front. True once the machine confirmed it.
function useOpenScale(program: NonNullable<Session['balance']>['program'] | undefined, online: boolean) {
  const [opened, setOpened] = useState(false);
  useFocusEffect(useCallback(() => {
    if (!program || !online) return;
    const release = holdScale({
      open: () => program('open'),
      close: () => program('close'),
      awake: () => AppState.currentState === 'active',
      onOpen: () => setOpened(true),
    });
    return () => {
      release();
      setOpened(false);
    };
  }, [program, online]));
  return opened;
}

type Command = 'arm' | 'cancel';

// Compares the settings from before arming with a fresh read to name the key and its new amount.
function SavedDose({ armed, last, baseline, request }: Readonly<{
  armed?: number;
  baseline?: ProgramRun['baseline'];
  last: number | null;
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
      {dose ? <DoseName button={dose.button} className="font-medium" name={dose.title} /> : <Text className="font-medium">Dose saved</Text>}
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
        <Text tone="muted" variant="detail">
          {reading ? 'Reading the saved dose…' : 'Check Doses for the saved amount.'}
        </Text>
      )}
    </Card>
  );
}

type Remembered = Readonly<{ button: number; name: string; weight: string }>;

function RememberedDose({ button, name, weight, off, fill }: Readonly<{ fill: (weight: string) => void; off: boolean }> & Remembered) {
  const press = useCallback(() => fill(weight), [fill, weight]);
  return (
    <Pressable accessibilityLabel={`Use ${weight} g, ${spokenDose(name, button)}`} accessibilityRole="button"
      accessibilityState={{ disabled: off }} className="min-h-12 flex-row items-center justify-between gap-3 active:opacity-60"
      disabled={off} onPress={press}>
      <DoseName button={button} name={name} />
      <Text className="shrink-0" tone={off ? 'muted' : 'accent'}>{`Use\u00A0${weight}\u00A0g`}</Text>
    </Pressable>
  );
}

function TargetWeight({ value, onChange, remembered, armed, armedOnMachine, connected, sending, arming, blocked, arm }: Readonly<{
  arm: (target: number) => void;
  armed?: number;
  armedOnMachine: boolean;
  arming: boolean;
  blocked: boolean;
  connected: boolean;
  onChange: (value: string) => void;
  remembered: Remembered[];
  sending: boolean;
  value: string;
}>) {
  const target = parseTarget(value, 1) ?? 0;
  const invalid = !target;
  const ready = armedOnMachine && armed === target;
  // The field is uncontrolled, so a remembered weight remounts it.
  const [fills, setFills] = useState(0);
  const fill = useCallback((weight: string) => {
    onChange(weight);
    setFills((count) => count + 1);
  }, [onChange]);
  const press = useCallback(() => arm(target), [arm, target]);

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
    if (arming) return 'Arming…';
    if (ready) return `Armed for ${tenths(target)} g`;
    return invalid ? 'Arm' : `Arm for ${tenths(target)} g`;
  }

  if (!connected) return (
    <Text tone="muted" variant="detail">
      Turn on an Acaia, Bookoo or Felicita Arc near the machine, set it to grams and disconnect
      it from other apps.
    </Text>
  );
  return (
    <Card className="gap-3">
      <NumberField
        key={fills}
        accessibilityLabel="Target weight in grams"
        decimal
        defaultValue={value}
        editable={!sending}
        label="Target weight (g)"
        onChangeText={onChange}
      />
      <Column>
        {remembered.map((dose) => <RememberedDose key={dose.button} {...dose} fill={fill} off={sending} />)}
      </Column>
      <Text tone={invalid ? 'error' : 'muted'} variant="detail">{hint()}</Text>
      {armedOnMachine && (
        <Text tone="muted" variant="detail">Disarms after two minutes without a dose key.</Text>
      )}
      <Action label={label()} off={blocked || sending || invalid || ready} primary run={press} />
    </Card>
  );
}

const goBack = () => router.back();

// One weighed shot teaches a dose key its pulses or valve-open time.
export default function ProgramByWeight() {
  const session = useSession();
  const balance = session.balance;
  const machineState = balance?.programState ?? 'idle';
  const phase = balance?.phase;
  const supported = supportsWeightLearning(balance?.mode ?? -1, !!balance?.program, supportsCommands(session));
  const reason = armBlock(session);
  const blocked = !supported || !!reason;
  const [value, setValue] = useState('36.0');
  const [pending, setPending] = useState<Command>();
  const sending = !!pending;
  const [error, setError] = useState('');
  const opened = useOpenScale(balance?.program, session.connected && !session.updating);
  const shot = isProgramShot(machineState);
  usePreventRemove(shot);
  const progress = programStep(machineState, phase);
  const connected = balance?.link === 3 && !balance.monitorLost;
  const live = connected ? balance.grams : null;
  // Tells sessions armed here from those armed in Home Assistant or on another phone. 0 is Home Assistant.
  const [page] = useState(() => 1 + Math.floor(Math.random() * 0xFFFFFFFF));
  const [run, setRun] = useState(() => startRun(balance && { state: balance.programState, own: false }));
  // Derived from the previous render, as React recommends instead of an effect.
  const followed = balance && !balance.monitorLost ? followRun(run, {
    state: machineState, own: balance.programOwner === page, phase, grams: live,
  }) : run;
  if (followed !== run) setRun(followed);
  const { target: armed, baseline, last, reached } = followed;
  const timed = baseline?.settings.mode === 2;
  // The machine keeps an earlier result. Without one of this visit the page starts over.
  const ended = machineState === 'saved' || machineState === 'failed';
  const state = ended && !followed.result ? 'idle' : machineState;
  const latest = useRef({ session, blocked });
  // Each time the page is in front. Another tab covers it without unmounting it.
  const visit = useRef<object>(undefined);
  const hasArmed = useRef(false);
  const inFlight = useRef<Command>(undefined);
  const owner = useRef(session.machineId);
  useEffect(() => {
    latest.current = { session, blocked };
  });

  const send = useCallback(async (command: Command, targetTenths = 0) => {
    const current = latest.current;
    const { balance, request, machineId } = current.session;
    const canceling = command === 'cancel';
    const cancelWarning = 'Cancel not confirmed. If water is still running, press STOP on the machine.';
    if (inFlight.current) return;
    if (!machineId || owner.current !== machineId || !balance?.program || !supportsCommands(current.session)) {
      if (canceling) setError(cancelWarning);
      return;
    }
    if (!canceling && !canArmWeight(balance, current.blocked)) return;
    const started = visit.current;
    const sameConnection = () => !!started && visit.current === started && latest.current.session.request === request &&
      latest.current.session.balance?.program === balance.program;
    inFlight.current = command;
    setPending(command);
    setError('');
    let sent: ((unsure?: boolean) => void) | undefined;
    try {
      const settings = canceling ? undefined : await machineCommands(request).settings();
      if (!sameConnection()) return;
      const { session: live, blocked } = latest.current;
      if (settings && settings.doseState !== 'loaded') throw new Error('Dose settings are unavailable.');
      if (settings && (settings.mode !== live.balance?.mode || !canArmWeight(live.balance, blocked))) {
        throw new Error('The machine or scale changed. Wait until it is ready and try again.');
      }
      if (settings) sent = (unsure) => setRun((old) => armRun(old, targetTenths, { settings, request }, unsure));
      if (!canceling) hasArmed.current = true;
      await balance.program(command, targetTenths, canceling ? 0 : page);
      if (sameConnection()) sent?.();
    } catch (error) {
      // The machine may have armed without its reply getting through.
      if (error instanceof UncertainMachineWrite) sent?.(true);
      const refused = error instanceof MachineCommandRejected && error.result === 1;
      if (canceling) setError(cancelWarning);
      else setError(refused ? 'Not armed: the machine is busy or its keypad is being programmed. Try again when that is finished.'
        : errorText(error, 'Not confirmed. Check your connection to the machine.'));
    } finally {
      inFlight.current = undefined;
      setPending(undefined);
    }
  }, [page]);
  const arm = useCallback((target: number) => { void send('arm', target); }, [send]);
  const cancel = useCallback(() => { void send('cancel'); }, [send]);

  useFocusEffect(useCallback(() => {
    visit.current = {};
    const machineId = owner.current;
    // Leaving before a dose key was pressed ends the session armed here, not one armed in Home Assistant.
    // end() queues behind a write still in flight, and the machine checks who armed and that no shot runs.
    return () => {
      visit.current = undefined;
      const current = latest.current.session;
      if (hasArmed.current && machineId === current.machineId) current.balance?.end(page);
      hasArmed.current = false;
    };
  }, [page]));

  const cancelLabel = pending === 'cancel' ? 'Canceling…' : 'Cancel';
  const finished = state === 'saved' || state === 'failed';
  // Doses taught by weight, offered as targets while the user picks one.
  const settings = session.settingsFresh ? session.settings : undefined;
  const remembered = settings?.doseState === 'loaded' ? settings.weighed.flatMap((weighed, i) => {
    const weight = Math.round(weighedTenths(weighed, settings.targets[i]) ?? 0);
    if (weight < 10 || weight > 1000) return [];
    return [{ button: i, name: doseName(settings, i), weight: tenths(weight) }];
  }) : [];

  const programAnother = useCallback(() => {
    setError('');
    setRun((old) => startRun(old.seen));
  }, []);

  function stepHint() {
    if (progress.step === 1) return 'Taring the scale…';
    if (progress.step === 2) {
      const pouring = armed === undefined ? 'The shot is running.'
        : `Closes at ${tenths(closesAt(armed))} g; the drip carries it to about ${tenths(armed)} g.`;
      return `${pouring} Tap Cancel or press STOP on the machine.`;
    }
    if (progress.step === 3) return 'Measuring drip. Keep the cup on the scale.';
    return 'Writing the dose to the machine…';
  }

  return (
    <SettingsScroll form>
      <Stack.Screen options={{ headerBackVisible: !shot, gestureEnabled: !shot }} />
      <SessionScale balance={balance} starting={!opened} />
      {!shot && !supported && (
        <Text tone="muted" variant="detail">
          {balance?.mode === 1 ? notInBrewByWeight : 'Waiting for the machine connection…'}
        </Text>
      )}
      {!shot && supported && <BlockHint reason={reason} />}
      {state !== 'idle' && (
        <Steps
          busy={progress.busy}
          failed={state === 'failed'}
          step={state === 'failed' ? Math.max(1, reached) : progress.step}
        />
      )}

      {supported && (state === 'idle' || state === 'armed') && (
        <TargetWeight arm={arm} armed={armed} armedOnMachine={state === 'armed'} arming={pending === 'arm'}
          blocked={!canArmWeight(balance, blocked)} connected={connected} onChange={setValue} remembered={remembered}
          sending={sending} value={value} />
      )}
      {state === 'armed' && <Action label={cancelLabel} off={sending} run={cancel} />}

      {shot && (
        <Card className="gap-3">
          <View className="flex-row items-baseline justify-between">
            <Text className="font-medium">{programSteps[progress.step]}</Text>
            <Text className="font-semibold tabular-nums" variant="title">
              {last === null ? '– g' : `${last.toFixed(1)} g`}
            </Text>
          </View>
          {armed !== undefined && <WeightBar grams={last} target={armed} />}
          <Text tone="muted" variant="detail">
            {stepHint()}
          </Text>
          {state === 'running' && <Action label={cancelLabel} off={sending} run={cancel} />}
        </Card>
      )}

      {state === 'saved' && (
        <SavedDose armed={armed} baseline={baseline} last={last} request={session.request} />
      )}

      {state === 'failed' && (
        <Card className="gap-2">
          <Text className="font-medium" tone="error">
            {timed && reached === 4 ? 'Save not confirmed' : 'Not saved'}
          </Text>
          <Text tone="muted" variant="detail">
            {programFailure(reached, timed)}
          </Text>
        </Card>
      )}

      <Notice message={error} />

      {finished && (
        <>
          <Action label="Done" primary run={goBack} />
          <Action label="Program another dose" run={programAnother} />
        </>
      )}
    </SettingsScroll>
  );
}
