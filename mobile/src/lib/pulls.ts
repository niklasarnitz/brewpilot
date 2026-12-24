import type { Snapshot } from '../ble/protocol.ts';
import { minimumShotMs } from './shots.ts';

type Groups = Pick<Snapshot['groups'][number], 'extracting' | 'cycle'>[];
export type Pull = { start: number; end?: number }; // Unix ms on the phone. A running pull has no end.
export type Pulls = { groups: Groups; pulls: (Pull | undefined)[]; at: number };

const maximumGapMs = 1000; // The machine sends its status every 250 ms.
const keepMs = 60_000;

// The running pull of each group, or its last one for a minute. The status carries no pull time, so a start or
// an end counts only if the app saw the group change without a gap in the updates.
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
  return { groups, pulls, at };
}
