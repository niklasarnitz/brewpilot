import type { decodeScaleActivity } from '@/ble/machine-settings';
import { scaleLinks } from '@/ble/protocol';

type Observation = ReturnType<typeof decodeScaleActivity>['groups'][number];

// What a scale shows: its weight and its connection.
export function scaleReading(scale?: Pick<Observation, 'link' | 'grams'> & { monitorLost?: boolean }, paired = true) {
  if (!scale || scale.monitorLost) return { label: 'Scale updates unavailable', grams: null, lost: false };
  if (!paired) return { label: 'No scale paired. Pair one under Settings, Scale.', grams: null, lost: false };
  const { link, grams } = scale;
  return { label: scaleLinks[link], grams: link === 3 ? grams : null, lost: link === 4 };
}

// Which group card shows which scale. A scale is in use in Brew by weight and while the machine connects to it for
// Program by weight. Both groups report a shared scale, so it belongs to the group weighing with it and is
// returned as shared in between. separate is undefined until the app knows whether group 2 has its own.
export function placeScales(groups: readonly Observation[], { mode, twoGroups, separate }: {
  mode: number; twoGroups: boolean; separate?: boolean;
}): { groups: (Observation | undefined)[]; shared?: Observation } {
  const used = groups.map((scale) => mode === 1 || scale.link !== 0 ? scale : undefined);
  if (!twoGroups) return { groups: used.slice(0, 1) };
  if (separate) return { groups: used };
  const weighing = used.map((scale) => scale && scale.phase !== 'idle' ? scale : undefined);
  return { groups: weighing, shared: separate === false && !weighing.some(Boolean) ? used[0] : undefined };
}
