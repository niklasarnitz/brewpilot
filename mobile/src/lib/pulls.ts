import { cleaningLimits } from '@/ble/machine-settings';
import type { Snapshot } from '@/ble/protocol';
import { type FinishedShot, minimumShotMs, type Shot } from '@/lib/shots';

type Groups = Pick<Snapshot['groups'][number], 'cycle' | 'extracting'>[];
export type Pull = { end?: number; start: number }; // Unix ms on the phone. A running pull has no end.
export type Wash = Groups[number] & { start: number }; // A flush or pause of a backflush that the app saw begin, in Unix ms.
// washes has the latest one of each group. It times the rest of the program too.
export type Pulls = { at: number; groups: Groups; pulls: (Pull | undefined)[]; washes: (Wash | undefined)[] };

const maximumGapMs = 1000; // The machine sends its status every 250 ms.
const keepMs = 60_000;

// Whether a flush or pause seen earlier can belong to the program that runs now: each phase since then has a longest time.
function sameProgram(seen: Wash, { cycle, extracting }: Groups[number], at: number) {
  const phases = 2 * (cycle - seen.cycle) + Number(seen.extracting) - Number(extracting) + 1;
  return at - seen.start <= phases * cleaningLimits.phaseMs + maximumGapMs;
}

// The running pull of each group, or its last one for a minute, and the wash of its backflush. The status carries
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
  const washes = groups.map((group, i) => {
    const { cycle, extracting } = group;
    const before = previous?.groups[i];
    if (!cycle || !before) return undefined;
    const wash = previous.washes[i];
    const seen = wash && (last || sameProgram(wash, group, at)) ? wash : undefined;
    if (before.cycle === cycle && before.extracting === extracting) return seen;
    if (last) return { cycle, extracting, start: at };
    // After a gap, an earlier one still times the same program. A step back or too much time means a new program.
    const later = before.cycle < cycle || (before.cycle === cycle && before.extracting);
    return later ? seen : undefined;
  });
  return { groups, pulls, washes, at };
}

// The machine's own duration of a pull in seconds, once it has sent it. Two shots of a group start at least
// one shot apart, so the start tells whether the app watched this pull or still has the one before.
export function recordedSeconds({ start }: Pull, group: number, finished: readonly FinishedShot[], shots: readonly Shot[]) {
  const watched = finished.find((shot) => shot.group === group && Math.abs(shot.start - start) < minimumShotMs);
  const record = watched && shots.find(({ key }) => key === watched.key);
  return record && !record.incomplete ? record.duration / 10 : undefined;
}
