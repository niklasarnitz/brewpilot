import { machineCommands, type MachineSettings, type programStates } from '@/ble/machine-settings';
import { doseAmount, doseName, type DoseSettings, doseValue, weighedTarget } from '@/lib/doses';
import { tenths } from '@/lib/format';
import type { MachineRequest } from '@/lib/machine-commands';

// The steps of one program-by-weight shot as the page lists them.
export const programSteps = ['Arm', 'Tare', 'Shot', 'Measure drip', 'Save', 'Done'] as const;
export const doneStep = programSteps.length - 1;

type ProgramState = (typeof programStates)[number];
type Phase = 'idle' | 'running' | 'settling' | 'taring' | undefined;

// While the shot pours or its result is saved, its page must stay open.
export const isProgramShot = (state?: ProgramState) => state === 'running' || state === 'saving';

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
      return { step: 0, busy: false };
  }
}

// What the page knows about the latest session. The machine keeps its last result until the next one, and
// Home Assistant can arm too, so everything known about one session is dropped when another one starts.
export type ProgramRun = {
  baseline?: { request: MachineRequest; settings: MachineSettings };
  // The last weight of the shot and the step it reached, -1 until a dose key starts it.
  last: number | null;
  // Armed by this page and still waiting for a dose key.
  own: boolean;
  reached: number;
  // It ended on this page.
  result: boolean;
  seen?: { own: boolean; state: ProgramState };
  // Known only if armed by this page, with the dose settings from before the shot.
  target?: number;
  // The reply to Arm was lost. The first reading after the reconnect shows if the machine armed.
  unsure?: boolean;
};
const newRun: ProgramRun = { own: false, last: null, reached: -1, result: false };
export const startRun = (seen?: ProgramRun['seen']): ProgramRun => ({ ...newRun, seen });

export const armRun = ({ seen }: ProgramRun, target: number, baseline?: ProgramRun['baseline'], unsure = false): ProgramRun =>
  ({ ...newRun, seen, own: true, unsure, target, baseline });

// Returns the same run if nothing changed. Call it only with live readings. own says that this page armed the reported session.
export function followRun(run: ProgramRun, { state, own, phase, grams }: {
  grams: number | null; own: boolean; phase: Phase; state: ProgramState;
}): ProgramRun {
  const { seen } = run;
  const changed = state !== seen?.state || own !== seen.own;
  let next = run;
  if (run.unsure) {
    next = { ...run, unsure: false };
    // Unchanged: not armed, or still armed by this page, maybe for the weight from before.
    if (!changed) next = own && state === 'armed' ? { ...next, target: undefined } : startRun(seen);
  }
  if (changed) {
    const armed = state === 'armed';
    // Another session than the run's. The machine can also report the page's own one before it confirms Arm, which
    // then calls armRun.
    const other = run.own ? !own : armed || own !== seen?.own;
    // A result that was there on the first reading belongs to an earlier visit.
    const result = !!seen && (state === 'saved' || state === 'failed');
    next = { ...(other ? startRun() : next), seen: { state, own }, own: armed && !other, result };
  }
  if (!isProgramShot(state)) return next;
  // While the result waits to be saved, the scale is free again and shows something else.
  const last = phase === 'idle' ? next.last : grams ?? next.last;
  const reached = programStep(state, phase).step;
  return last === next.last && reached === next.reached ? next : { ...next, last, reached };
}

export const notInBrewByWeight = 'Not needed in Brew by weight: the scale stops every shot at its target.';

export function supportsWeightLearning(mode: number, hasProgram: boolean, hasSettings: boolean) {
  return hasProgram && (mode === 0 || (mode === 2 && hasSettings));
}

// A page can disappear while Bluetooth is down. Keep its disarm until the machine confirms
// it or a fresh reading shows that the session has ended, started pouring or changed hands.
export function pendingDisarms() {
  const pending = new Map<string, { owner: number; sending: boolean }>();

  async function end(id: string, owner: number, request: MachineRequest) {
    const attempt = { owner, sending: true };
    pending.set(id, attempt);
    try {
      await machineCommands(request).teach('disarm', 0, owner);
      if (pending.get(id) === attempt) pending.delete(id);
    } catch {
      attempt.sending = false;
    }
  }

  return {
    end,
    rearm(id: string, owner: number) {
      if (pending.get(id)?.owner === owner) pending.delete(id);
    },
    reconcile(id: string, { programOwner, programState }: { programOwner: number; programState: ProgramState }, request: MachineRequest) {
      const attempt = pending.get(id);
      if (!attempt || attempt.sending) return;
      if (programState === 'armed' && programOwner === attempt.owner) return end(id, programOwner, request);
      pending.delete(id);
    },
  };
}

export function programFailure(step: number, timed: boolean) {
  const keep = 'The key keeps its previous amount.';
  if (step < 1) return `Two minutes passed without a dose key, or the shot stopped at once. ${keep}`;
  if (step === 1) return `The scale did not read zero within three seconds after the tare, or the session was canceled. ${keep}`;
  if (step === 2) return `The session was canceled, the shot timed out, the scale stopped reporting, the cup was lifted or the weight jumped. ${keep}`;
  if (step === 3) {
    const cause = timed
      ? 'The cup was lifted, the weight exceeded the target by more than 10 g, or the scale lost its reading.'
      : 'The cup was lifted, the weight exceeded the target by more than 10 g, the scale stopped reporting or no flow was measured near the target.';
    return `${cause} ${keep}`;
  }
  return timed ? 'The machine rejected the duration or could not confirm the save. Check Doses.'
    : `The machine could not write the dose. ${keep}`;
}

export function canArmWeight(
  balance: { link: number; monitorLost?: boolean; programState: ProgramState } | undefined,
  busy: boolean,
) {
  return !busy && balance?.link === 3 && !balance.monitorLost && !isProgramShot(balance.programState);
}

// Program by weight closes the valve early, in 0.1 g, because the drip carries the shot on.
export const closesAt = (target: number) => target - Math.min(Math.floor(target / 20), 20);

const same = (a: MachineSettings['weighed'][number], b: MachineSettings['weighed'][number]) =>
  a.amount === b.amount && a.tenths === b.tenths && a.flow === b.flow;

// The dose key the shot taught: the one whose target or weighed record changed, so a shot that
// saves the same amount still names its key. Pulses in Volumetric mode, seconds in Timed mode.
export function learnedDose(before: DoseSettings, after: DoseSettings) {
  if (after.doseState !== 'loaded' || after.mode !== before.mode) return undefined;
  const key = after.targets.findIndex((target, i) => target !== before.targets[i] || !same(after.weighed[i], before.weighed[i]));
  if (key === -1) return undefined;
  const name = doseName(after, key);
  const grams = after.weighed[key].tenths;
  const amount = doseAmount(after.mode, after.targets[key]);
  const previous = before.targets[key];
  return {
    button: key,
    title: grams ? `${name} saved for ${tenths(grams)} g` : `${name} saved`,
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
  return `This shot ended at ${tenths(final)} g after ${doseAmount(mode, shot)}. ` +
    `The saved dose is ${doseAmount(mode, Math.abs(saved))} ${saved < 0 ? 'less' : 'more'}.`;
}
