import type { Snapshot } from '@/ble/protocol';
import { type FinishedShot, minimumShotMs, type Shot } from '@/lib/shots';

type Groups = Pick<Snapshot['groups'][number], 'cycle' | 'extracting'>[];
export type Pull = { end?: number; start: number }; // Unix ms on the phone. A running pull has no end.
// phases is when the current flush or pause of each group's backflush began, in Unix ms.
export type Pulls = { at: number; groups: Groups; phases: (number | undefined)[]; pulls: (Pull | undefined)[] };

const maximumGapMs = 1000; // The machine sends its status every 250 ms.
const keepMs = 60_000;

// The running pull of each group, or its last one for a minute, and the phase of its backflush. The status carries
// no times, so a start or an end counts only if the app saw the group change without a gap in the updates.
export function trackPulls(previous: Pulls | undefined, groups: Groups, at: number): Pulls {
  const last = previous && at - previous.at <= maximumGapMs ? previous : undefined;
  const pulling = (group?: Groups[number]) => !!group?.extracting && !group.cycle;
  const pulls = groups.map((group, i) => {
    const pull = previous?.pulls[i];
    if (pulling(group)) {
      if (!last) return undefined;
      return pulling(last.groups[i]) ? pull : { start: at };
    }
    if (!pull || group.extracting) return undefined;
    if (pull.end !== undefined) return at - pull.end < keepMs ? pull : undefined;
    return last && at - pull.start >= minimumShotMs ? { ...pull, end: at } : undefined;
  });
  const phases = groups.map(({ cycle, extracting }, i) => {
    const before = last?.groups[i];
    if (!cycle || !before) return undefined;
    return before.cycle === cycle && before.extracting === extracting ? last.phases[i] : at;
  });
  return { groups, pulls, phases, at };
}

// The machine's own duration of a pull in seconds, once it has sent it. Two shots of a group start at least
// one shot apart, so the start tells whether the app watched this pull or still has the one before.
export function recordedSeconds({ start }: Pull, group: number, finished: readonly FinishedShot[], shots: readonly Shot[]) {
  const watched = finished.find((shot) => shot.group === group && Math.abs(shot.start - start) < minimumShotMs);
  const record = watched && shots.find(({ key }) => key === watched.key);
  return record && !record.incomplete ? record.duration / 10 : undefined;
}
