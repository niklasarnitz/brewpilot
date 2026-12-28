import { outcomes } from '@/ble/protocol';
import { formatCount, formatDate } from '@/lib/format';
import type { Shot } from '@/lib/shots';

// When a shot ended, and on which group if the machine has two.
export function shotTime({ time, estimatedTime, group }: Pick<Shot, 'time' | 'estimatedTime' | 'group'>, twoGroups: boolean, now?: Date) {
  const date = time === null ? 'Time unknown' : formatDate(time, now);
  return `${date}${estimatedTime ? ' (estimated)' : ''}${twoGroups && group ? ` · Group ${group}` : ''}`;
}

export const tenths = (value: number) => (value / 10).toFixed(1);

// Flow meter pulses against their target, when there is one.
export function pulseCount(pulses: number, target: number) {
  const amount = target ? `${formatCount(pulses)} / ${formatCount(target)}` : formatCount(pulses);
  return `${amount} pulses`;
}

// For the list: final weight against its target, else pulses against theirs.
export function shotAmount(shot: Shot) {
  if (shot.weight === null) return pulseCount(shot.pulses, shot.targetPulses);
  const weight = tenths(shot.weight);
  const amount = shot.targetWeight ? `${weight} / ${tenths(shot.targetWeight)}` : weight;
  return `${amount} g`;
}

export function shotOutcome(shot: Shot) {
  if (shot.incomplete) return 'Incomplete capture';
  const parts = [shot.outcome === null ? 'Watched in the app' : outcomes[shot.outcome]];
  if (shot.programming) parts.push('Programming');
  // The machine closes the valve early by what it expects to drip in. After STOP it was the user.
  if (shot.correction && shot.outcome === 0) parts.push(`Stopped ${tenths(shot.correction)} g early`);
  return parts.join(' · ');
}

// The target of a finished shot, above its weight or pulses. Empty without one.
export function shotTarget({ targetWeight, targetPulses, weight }: Pick<Shot, 'targetWeight' | 'targetPulses' | 'weight'>) {
  if (targetWeight) return `Target ${tenths(targetWeight)} g`;
  return targetPulses ? `Target ${formatCount(targetPulses)}${weight === null ? '' : ' pulses'}` : '';
}

// What a finished shot says below its time, weight and chart. Without a weight its pulses stand there.
export function shotDetails(shot: Shot): [string, string][] {
  if (shot.incomplete) return [['Record', 'No machine summary received']];
  const pulseControl = shot.targetPulses ? 'Flow meter' : 'No pulse target';
  return [
    ...(shot.weight === null ? [] : [['Flow meter', pulseCount(shot.pulses, shot.targetPulses)] as [string, string]]),
    ['Control', shot.byWeight ? 'Weight' : pulseControl],
    ['Result', shotOutcome(shot)],
    ['Record', shot.seq === null ? 'Not on the machine yet' : `#${shot.seq} · power-on ${shot.boot}`],
  ];
}
