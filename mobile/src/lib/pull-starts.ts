import type { Snapshot } from '../ble/protocol.ts';

type Groups = Pick<Snapshot['groups'][number], 'extracting' | 'cycle'>[];
export type PullStarts = { groups: Groups; starts: (number | undefined)[]; at: number };

const maximumGapMs = 1000; // The machine sends its status every 250 ms.

// When each running pull began, in the phone's Unix ms. The status carries no pull time, so a start counts
// only if the app saw the group go from idle to extracting without a gap in the updates.
export function trackPulls(previous: PullStarts | undefined, groups: Groups, at: number): PullStarts {
  const last = previous && at - previous.at <= maximumGapMs ? previous : undefined;
  const pulling = (group?: Groups[number]) => !!group?.extracting && !group.cycle;
  const starts = groups.map((group, i) => {
    if (!last || !pulling(group)) return undefined;
    return pulling(last.groups[i]) ? last.starts[i] : at;
  });
  return { groups, starts, at };
}
