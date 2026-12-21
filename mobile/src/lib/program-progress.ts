import type { programStates } from '@/ble/protocol';
import type { MachineSettings } from '@/ble/machine-settings';
import type { Session } from '@/context/machine';

// The steps of one program-by-weight shot as the page lists them.
export const programSteps = ['Arm', 'Tare', 'Pour', 'Measure drip', 'Save', 'Done'] as const;
export const doneStep = programSteps.length - 1;

type ProgramState = (typeof programStates)[number];
type Phase = 'idle' | 'taring' | 'running' | 'settling' | undefined;

// The step in progress, or the next one while the machine waits for the user (armed). After the
// target the firmware reports saving both while it still weighs the drip (its scale phase is
// settling) and while it writes the result (the group released the scale). Firmware without the
// phase byte counts all of saving as the drip.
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

// One bar for the pour and the drip after it, as fractions of its width: the cup up to the
// target, the drip past it and where the target sits. Overshoot widens the scale instead of
// running off the end.
export function weightBar(grams: number | null, target: number) {
  const weight = Math.max(0, grams ?? 0);
  const full = Math.max(target * 1.15, weight);
  return {
    fill: Math.min(weight, target) / full,
    drip: Math.max(0, weight - target) / full,
    target: target / full,
  };
}

export function supportsWeightLearning(mode: number, hasProgram: boolean, hasSettings: boolean) {
  return hasProgram && (mode === 0 || (mode === 2 && hasSettings));
}

// BLE reconnects replace the command queue, but keep the selected request. The current end()
// reads firmware state and cancels only an open or armed session.
export function endWeightLearning(
  owner: Session['request'] | undefined,
  { request, balance }: { request: Session['request']; balance?: Pick<NonNullable<Session['balance']>, 'end'> },
) {
  if (owner === request) return balance?.end();
}

export function programFailure(step: number, timed: boolean) {
  const keep = 'The key keeps its previous amount.';
  if (step < 1) return `Two minutes passed without a dose key, or the session was canceled. ${keep}`;
  if (step === 1) return `The scale did not read zero within three seconds after the tare, or the session was canceled. ${keep}`;
  if (step === 2) return `The session was canceled, the pour timed out, the scale stopped reporting, the cup was lifted or the weight jumped. ${keep}`;
  if (step === 3) {
    const cause = timed
      ? 'The cup was lifted, more than 5 g dripped in after the stop, or the scale lost its reading.'
      : 'The cup was lifted, more than 5 g dripped in after the stop, the scale stopped reporting or no flow was measured near the target.';
    return `${cause} ${keep}`;
  }
  return timed ? 'The machine rejected the duration or could not confirm the save. Check Dose settings.'
    : `The machine could not write the dose. ${keep}`;
}

export function canArmWeight(
  balance: { link: number; programState: ProgramState; monitorLost?: boolean } | undefined,
  busy: boolean,
) {
  return !busy && balance?.link === 3 && !balance.monitorLost &&
    (balance.programState === 'open' || balance.programState === 'armed');
}

// The dose key the shot taught: the one whose saved value changed. A learned value equal to
// the old one changes nothing, so the summary then names no key.
export function learnedDose(before: readonly number[], after: readonly number[]) {
  const key = after.findIndex((target, i) => target !== before[i]);
  return key < 0 ? undefined : { key, before: before[key], after: after[key] };
}

export function timedTargets(settings: Pick<MachineSettings, 'mode' | 'doseState' | 'targets'>) {
  if (settings.mode !== 2 || settings.doseState !== 'loaded') {
    throw new Error('Timed dose settings are unavailable.');
  }
  return settings.targets;
}

export function learnedDuration(before: readonly number[], settings: Parameters<typeof timedTargets>[0]) {
  const dose = learnedDose(before, timedTargets(settings));
  return dose && { key: dose.key, change: `${dose.before} ms → ${dose.after} ms` };
}
