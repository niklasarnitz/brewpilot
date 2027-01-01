import type { Cleaning } from '@/ble/machine-settings';
import type { Snapshot } from '@/ble/protocol';

type Group = Pick<Snapshot['groups'][number], 'cycle' | 'extracting'>;
type Program = Pick<Cleaning, 'cycles' | 'pauseMs' | 'pumpMs'>;

// Where a backflush is, in ms of its whole program. There is no pause after the last flush.
// seen is the latest flush or pause that the app saw begin, seenMs ago.
export function washProgress({ pumpMs, pauseMs, cycles }: Program, group: Group, seen = group, seenMs = 0) {
  const total = cycles * pumpMs + (cycles - 1) * pauseMs;
  const startOf = ({ cycle, extracting }: Group) => (cycle - 1) * (pumpMs + pauseMs) + (extracting ? 0 : pumpMs);
  const start = startOf(group);
  const end = Math.min(total, start + (group.extracting ? pumpMs : pauseMs));
  // The next status may come late, so a phase waits at its end.
  const done = Math.min(end, Math.max(start, startOf(seen) + seenMs));
  return { done, total };
}

// The flushes and pauses of a program, as fractions of its length.
export function washParts({ pumpMs, pauseMs, cycles }: Program) {
  const total = cycles * pumpMs + (cycles - 1) * pauseMs;
  const parts = (offset: number, ms: number, count: number) => Array.from({ length: count }, (_, i) => (
    { start: (i * (pumpMs + pauseMs) + offset) / total, width: ms / total }));
  return { flushes: parts(0, pumpMs, cycles), pauses: parts(pumpMs, pauseMs, cycles - 1) };
}
