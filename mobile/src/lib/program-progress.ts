import type { programStates } from '@/ble/protocol';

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

// The dose key the shot taught: the one whose saved count changed. A learned count equal to
// the old one changes nothing, so the summary then names no key.
export function learnedDose(before: number[], after: number[]) {
  const key = after.findIndex((pulses, i) => pulses !== before[i]);
  return key < 0 ? undefined : { key, before: before[key], after: after[key] };
}
