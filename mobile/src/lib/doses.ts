import type { MachineSettings } from '@/ble/machine-settings';
import { buttons, type Snapshot } from '@/ble/protocol';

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
  { target, button, taring }: Pick<Snapshot['groups'][number], 'target' | 'button' | 'taring'>,
  settings: Pick<MachineSettings, 'mode' | 'doseState' | 'targets'> | undefined,
  learning: boolean,
) {
  if (target) return { unit: 'pulses' as const, amount: target };
  if (taring || learning || !settings?.mode || settings.doseState !== 'loaded') return undefined;
  const amount = settings.targets[buttons.indexOf(button)];
  return amount ? { unit: settings.mode === 1 ? 'grams' as const : 'time' as const, amount } : undefined;
}

type Weighed = { amount: number; tenths: number; flow: number };

// The weight in 0.1 g that a target pours: the weighed shot plus the measured flow (micrograms per
// pulse or ms) for the difference. Undefined without a measured flow or target, or below 1.0 g.
export function weighedTenths({ amount, tenths, flow }: Weighed, target: number) {
  if (!flow || !target) return undefined;
  const current = tenths + ((target - amount) * flow) / 100000;
  return current < 10 ? undefined : current;
}

// The target that pours a wanted weight in 0.1 g, given a measured flow.
export function weighedTarget({ amount, tenths, flow }: Weighed, wanted: number) {
  return Math.max(1, Math.round(amount + ((wanted - tenths) * 100000) / flow));
}
