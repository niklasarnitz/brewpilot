import { type decodeScaleActivity, selectScaleObservation } from '@/ble/machine-settings';
import { scaleLinks } from '@/ble/protocol';

type Observation = ReturnType<typeof decodeScaleActivity>['groups'][number];

// What a scale shows: its weight and its connection.
export function scaleReading(scale?: Pick<Observation, 'grams' | 'link'> & { monitorLost?: boolean }, paired = true) {
  if (!scale || scale.monitorLost) return { label: 'Scale updates unavailable', grams: null, lost: false };
  if (!paired) return { label: 'No scale paired. Pair one under Settings, Scale.', grams: null, lost: false };
  const { link, grams } = scale;
  return { label: scaleLinks[link], grams: link === 3 ? grams : null, lost: link === 4 };
}

// Which group card shows which scale. A scale is in use in Brew by weight and while the machine connects to it for
// Program by weight. Both groups report a shared scale, so it belongs to the group weighing with it and is
// returned as shared in between. separate is undefined until the app knows whether group 2 has its own.
export function placeScales(groups: readonly Observation[], { mode, twoGroups, separate }: {
  mode: number; separate?: boolean; twoGroups: boolean;
}): { groups: (Observation | undefined)[]; shared?: Observation } {
  const used = groups.map((scale) => mode === 1 || scale.link !== 0 ? scale : undefined);
  if (!twoGroups) return { groups: used.slice(0, 1) };
  if (separate) return { groups: used };
  const weighing = used.map((scale) => scale && scale.phase !== 'idle' ? scale : undefined);
  return { groups: weighing, shared: separate === false && !weighing.some(Boolean) ? used[0] : undefined };
}

// The scales on the Program by weight page. The group whose dose key is pressed first runs the session with its own
// scale. So with two scales both show, also one that is not connected, and missing says what that means.
export function programScales(
  scale: { groups: Observation[]; monitorLost?: boolean } | undefined,
  { twoGroups, separate, starting }: { separate?: boolean; starting: boolean; twoGroups: boolean },
) {
  const monitorLost = scale?.monitorLost;
  const read = (observation?: Observation) => {
    const reading = scaleReading(observation && { ...observation, monitorLost });
    return starting && observation?.link === 0 && !monitorLost ? { ...reading, label: 'Starting…' } : reading;
  };
  if (!scale || !twoGroups || !separate) return { readings: [{ name: undefined, ...read(scale && selectScaleObservation(scale)) }] };
  const { groups } = scale;
  const ready = groups.findIndex(({ link }) => link === 3);
  const other = groups.findIndex(({ link }) => link !== 3);
  return {
    readings: groups.map((observation, i) => ({ name: `Group ${i + 1}`, ...read(observation) })),
    missing: !monitorLost && ready !== -1 && other !== -1
      ? `Group ${other + 1} has no scale connected. Only group ${ready + 1} can program a dose.` : undefined,
  };
}
