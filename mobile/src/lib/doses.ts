import type { MachineCommands, MachineSettings } from '@/ble/machine-settings';
import { buttons, type Snapshot } from '@/ble/protocol';
import { formatCount, secondsText, tenths } from '@/lib/format';

export const doseKeys = [0, 1, 2, 3];
export const loadSettings = (commands: MachineCommands) => commands.settings();
export const dosesUnavailable = 'Dose settings are temporarily unavailable. Continuous still works. Wait for the machine to recover';

// A key's own name, or its label without one. Every dose is called what its key is called now, old shots too.
export function doseName(settings: Pick<MachineSettings, 'doseState' | 'names'> | undefined, button: number) {
  const name = settings?.doseState === 'loaded' ? settings.names[button]?.trim() : undefined;
  return name || buttons[button] || 'Shot';
}

// For screen readers, which don't get the key symbol: a name with its key, unless the name says it.
export function spokenDose(name: string, button: number) {
  const key = buttons[button];
  return !key || name.includes(key) ? name : `${name}, ${key}`;
}

// What ends the running dose of a group: pulses, 0.1 g or ms. Nothing for Continuous, before the
// tare is done and while a dose is learned. The machine reports only pulse targets itself.
export function runningTarget(
  { target, button, taring }: Pick<Snapshot['groups'][number], 'button' | 'target' | 'taring'>,
  settings: Pick<MachineSettings, 'doseState' | 'mode' | 'targets'> | undefined,
  learning: boolean,
) {
  if (target) return { unit: 'pulses' as const, amount: target };
  if (taring || learning || !settings?.mode || settings.doseState !== 'loaded') return undefined;
  const amount = settings.targets[buttons.indexOf(button)];
  return amount ? { unit: settings.mode === 1 ? 'grams' as const : 'time' as const, amount } : undefined;
}

// A target in the unit of its mode: pulses, g or s.
export function doseValue(mode: number, amount: number) {
  if (mode === 1) return tenths(amount);
  return mode === 2 ? secondsText(amount) : formatCount(amount);
}

export function doseAmount(mode: number, amount: number) {
  const unit = ['pulses', 'g', 's'][mode];
  return `${doseValue(mode, amount)} ${mode === 0 && amount === 1 ? 'pulse' : unit}`;
}

type Weighed = { amount: number; flow: number; tenths: number };

// The weight in 0.1 g that a target pours: the weighed shot plus the measured flow (micrograms per
// pulse or ms) for the difference. Undefined without a measured flow or target, or below 1.0 g.
export function weighedTenths({ amount, tenths, flow }: Weighed, target: number) {
  if (!flow || !target) return undefined;
  const current = tenths + ((target - amount) * flow) / 100_000;
  return current < 10 ? undefined : current;
}

// The target that pours a wanted weight in 0.1 g, given a measured flow.
export function weighedTarget({ amount, tenths, flow }: Weighed, wanted: number) {
  return Math.max(1, Math.round(amount + ((wanted - tenths) * 100_000) / flow));
}

export type DoseSettings = Pick<MachineSettings, 'doseState' | 'mode' | 'names' | 'targets' | 'weighed'>;

// How the list shows a key. Its weight is an estimate from the current settings, so it hides while those are not fresh.
export function doseSummary(settings: DoseSettings | undefined, button: number, fresh: boolean) {
  const name = doseName(settings, button);
  if (settings?.doseState !== 'loaded') return { name, detail: '', amount: '' };
  const { mode, targets, weighed } = settings;
  const weight = fresh && mode !== 1 ? weighedTenths(weighed[button], targets[button]) : undefined;
  return {
    name,
    detail: [name !== buttons[button] && buttons[button], weight !== undefined && `≈ ${tenths(weight)} g`].filter(Boolean).join(' · '),
    amount: targets[button] ? doseAmount(mode, targets[button]) : 'Not set',
  };
}

// One of several writes failed after others were saved. The cause says why.
export class PartlySaved extends Error {
  constructor(message: string, cause: unknown) {
    super(message, { cause });
    this.name = 'PartlySaved';
  }
}

// Writes what changed. The amount goes first: the machine rejects it if its mode or a target changed elsewhere.
export async function saveDose(
  commands: Pick<MachineCommands, 'setName' | 'setTargets'>,
  { revision, targets }: Pick<MachineSettings, 'revision' | 'targets'>,
  button: number,
  { target, name }: { name?: string; target?: number },
) {
  if (target !== undefined) await commands.setTargets(revision, targets.map((stored, i) => i === button ? target : stored));
  if (name === undefined) return;
  try {
    await commands.setName(button, name);
  } catch (error) {
    throw target === undefined ? error : new PartlySaved('The amount was saved, the name was not confirmed.', error);
  }
}
