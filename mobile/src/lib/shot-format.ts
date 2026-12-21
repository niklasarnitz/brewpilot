import { buttons, outcomes } from '@/ble/protocol';
import type { Shot } from '@/lib/shots';

export function shotTime(shot: Shot) {
  if (shot.time === null) return 'Time unknown';
  const date = new Date(shot.time);
  const time = date.toLocaleTimeString([], { hour: '2-digit', minute: '2-digit' });
  if (date.toDateString() === new Date().toDateString()) return `Today ${time}`;
  return `${date.toLocaleDateString([], { day: 'numeric', month: 'short' })} ${time}`;
}

export function shotTitle(shot: Shot) {
  return `Group ${shot.group} · ${buttons[shot.button] || 'Shot'}`;
}

export const tenths = (value: number) => (value / 10).toFixed(1);

// Flow meter pulses against their target, when there is one.
export function pulseCount(pulses: number, target: number) {
  const amount = target ? `${pulses} / ${target}` : pulses;
  return `${amount} pulses`;
}

// Final weight against its target, else pulses against theirs.
export function shotAmount(shot: Shot) {
  if (shot.weight === null) return pulseCount(shot.pulses, shot.targetPulses);
  const weight = tenths(shot.weight);
  const amount = shot.targetWeight ? `${weight} / ${tenths(shot.targetWeight)}` : weight;
  return `${amount} g`;
}

export function shotOutcome(shot: Shot) {
  const parts = [shot.outcome === null ? 'Watched in the app' : outcomes[shot.outcome]];
  if (shot.programming) parts.push('Programming');
  if (shot.correction) parts.push(`Stopped ${tenths(shot.correction)} g early`);
  return parts.join(' · ');
}
