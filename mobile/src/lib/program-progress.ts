import type { MachineSettings, programStates } from '@/ble/machine-settings';
import type { Session } from '@/context/machine';
import { doseName, weighedTarget } from '@/lib/doses';
import { formatCount, secondsText } from '@/lib/format';

// The steps of one program-by-weight shot as the page lists them.
export const programSteps = ['Arm', 'Tare', 'Shot', 'Measure drip', 'Save', 'Done'] as const;
export const doneStep = programSteps.length - 1;

type ProgramState = (typeof programStates)[number];
type Phase = 'idle' | 'taring' | 'running' | 'settling' | undefined;

// The step in progress, or the next one while the machine waits for the user (armed). After the
// target the firmware reports saving both while it still weighs the drip (its scale phase is
// settling) and while it writes the result (the group released the scale).
export function programStep(state: ProgramState, phase: Phase) {
  switch (state) {
    case 'armed':
      return { step: 1, busy: false };
    case 'running':
      return { step: phase === 'taring' ? 1 : 2, busy: true };
    case 'saving':
      return { step: phase === 'idle' ? 4 : 3, busy: true };
    case 'saved':
      return { step: doneStep, busy: false };
    default:
      return { step: 0, busy: state === 'idle' };
  }
}

// One bar for the shot and the drip after it, as fractions of its width: the cup up to the weight
// that closes the valve, the drip past it and where the target sits. Overshoot widens the scale instead of
// running off the end.
export function weightBar(grams: number | null, target: number) {
  const weight = Math.max(0, grams ?? 0);
  const closed = closesAt(target);
  const full = Math.max(target * 1.15, weight);
  return {
    fill: Math.min(weight, closed) / full,
    drip: Math.max(0, weight - closed) / full,
    target: target / full,
  };
}

export function supportsWeightLearning(mode: number, hasProgram: boolean, hasSettings: boolean) {
  return hasProgram && (mode === 0 || (mode === 2 && hasSettings));
}

// Reconnects can replace the request function. Cancel only through the current connection
// to the same machine. The firmware ends only an open or armed session.
export function endWeightLearning(
  owner: Session['machineId'],
  { machineId, balance }: { machineId: Session['machineId']; balance?: Pick<NonNullable<Session['balance']>, 'end'> },
) {
  if (owner && owner === machineId) return balance?.end();
}

export function programFailure(step: number, timed: boolean) {
  const keep = 'The key keeps its previous amount.';
  if (step < 1) return `Two minutes passed without a dose key, or the session was canceled. ${keep}`;
  if (step === 1) return `The scale did not read zero within three seconds after the tare, or the session was canceled. ${keep}`;
  if (step === 2) return `The session was canceled, the shot timed out, the scale stopped reporting, the cup was lifted or the weight jumped. ${keep}`;
  if (step === 3) {
    const cause = timed
      ? 'The cup was lifted, the weight exceeded the target by more than 10 g, or the scale lost its reading.'
      : 'The cup was lifted, the weight exceeded the target by more than 10 g, the scale stopped reporting or no flow was measured near the target.';
    return `${cause} ${keep}`;
  }
  return timed ? 'The machine rejected the duration or could not confirm the save. Check Doses & hot water.'
    : `The machine could not write the dose. ${keep}`;
}

export function canArmWeight(
  balance: { link: number; programState: ProgramState; monitorLost?: boolean } | undefined,
  busy: boolean,
) {
  return !busy && balance?.link === 3 && !balance.monitorLost &&
    (balance.programState === 'open' || balance.programState === 'armed');
}

// Program by weight closes the valve early, in 0.1 g, because the drip carries the shot on.
export const closesAt = (target: number) => target - Math.min(Math.floor(target / 20), 20);

type DoseSettings = Pick<MachineSettings, 'mode' | 'doseState' | 'targets' | 'names' | 'weighed'>;
const same = (a: MachineSettings['weighed'][number], b: MachineSettings['weighed'][number]) =>
  a.amount === b.amount && a.tenths === b.tenths && a.flow === b.flow;

const doseValue = (mode: number, amount: number) => mode === 2 ? secondsText(amount) : formatCount(amount);
function doseAmount(mode: number, amount: number) {
  if (mode === 2) return `${doseValue(mode, amount)} s`;
  return amount === 1 ? '1 pulse' : `${doseValue(mode, amount)} pulses`;
}

// The dose key the shot taught: the one whose target or weighed record changed, so a shot that
// saves the same amount still names its key. Pulses in Volumetric mode, seconds in Timed mode.
export function learnedDose(before: DoseSettings, after: DoseSettings) {
  if (after.doseState !== 'loaded' || after.mode !== before.mode) return undefined;
  const key = after.targets.findIndex((target, i) => target !== before.targets[i] || !same(after.weighed[i], before.weighed[i]));
  if (key < 0) return undefined;
  const name = doseName(after, key);
  const grams = after.weighed[key].tenths;
  const amount = doseAmount(after.mode, after.targets[key]);
  const previous = before.targets[key];
  return {
    button: key,
    title: grams ? `${name} saved for ${(grams / 10).toFixed(1)} g` : `${name} saved`,
    change: previous ? `${amount} (before: ${doseValue(after.mode, previous)})` : amount,
    mode: after.mode,
    weighed: after.weighed[key],
  };
}

// What the machine changed between the shot and the dose it saved. The record holds only the saved
// amount, so its measured flow gives back what the shot itself used to reach its final weight.
export function shotCorrection(
  { mode, weighed }: Pick<NonNullable<ReturnType<typeof learnedDose>>, 'mode' | 'weighed'>,
  final: number,
) {
  if (!weighed.flow) return undefined;
  const shot = weighedTarget(weighed, final);
  const saved = weighed.amount - shot;
  if (!saved) return undefined;
  return `This shot ended at ${(final / 10).toFixed(1)} g after ${doseAmount(mode, shot)}. ` +
    `The saved dose is ${doseAmount(mode, Math.abs(saved))} ${saved < 0 ? 'less' : 'more'}.`;
}
