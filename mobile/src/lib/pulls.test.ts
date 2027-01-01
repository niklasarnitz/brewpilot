import { test } from 'vitest';
import { type Pulls, recordedSeconds, trackPulls } from '@/lib/pulls';
import type { FinishedShot, Shot } from '@/lib/shots';
import { assert } from '@/test/assert';

type Group = Parameters<typeof trackPulls>[1][number];
type Step = [number, ...Group[]];
const asShot = (part: Partial<Shot>) => part as Shot;

const idle = { extracting: false, cycle: 0 };
const pull = { extracting: true, cycle: 0 };
const wash = { extracting: true, cycle: 1 };
// Repeats each step's groups every 250 ms until the next step, as the machine does.
function track(...steps: Step[]) {
  let state: Pulls | undefined;
  for (const [i, [from, ...groups]] of steps.entries()) {
    for (let at = from; at < (steps.at(i + 1)?.[0] ?? from + 1); at += 250) state = trackPulls(state, groups, at);
  }
  assert.isDefined(state);
  return state;
}
const run = (...steps: Step[]) => track(...steps).pulls;

test('a pull starts with its first status, and each group has its own', () => {
  assert.deepStrictEqual(run([1000, idle, idle], [1250, pull, idle], [1750, pull, pull]), [{ start: 1250 }, { start: 1750 }]);
});

test('a finished pull keeps its time for a minute or until the next pull or wash', () => {
  const shot: Step[] = [[1000, idle], [1250, pull], [8250, idle]];
  assert.deepStrictEqual(run(...shot), [{ start: 1250, end: 8250 }]);
  assert.deepStrictEqual(run(...shot, [68_000, idle]), [{ start: 1250, end: 8250 }]);
  assert.deepStrictEqual(run(...shot, [68_250, idle]), [undefined]);
  assert.deepStrictEqual(run(...shot, [10_000, pull]), [{ start: 10_000 }]);
  assert.deepStrictEqual(run(...shot, [10_000, wash]), [undefined]);
});

test('a flush shorter than a shot leaves no time', () => {
  assert.deepStrictEqual(run([1000, idle], [1250, pull], [6000, idle]), [undefined]);
  assert.deepStrictEqual(run([1000, idle], [1250, pull], [6250, idle]), [{ start: 1250, end: 6250 }]);
});

test('a pull whose start or end the app missed has no time', () => {
  const states = (...steps: [number, Group][]) => {
    const state = steps.reduce<Pulls | undefined>((previous, [at, group]) => trackPulls(previous, [group], at), undefined);
    assert.isDefined(state);
    return state.pulls;
  };
  assert.deepStrictEqual(states([1000, pull], [1250, pull]), [undefined]);
  assert.deepStrictEqual(states([1000, idle], [5000, pull], [5250, pull]), [undefined]);
  assert.deepStrictEqual(states([1000, idle], [1250, pull], [9000, idle]), [undefined]);
});

test('each flush and pause of a backflush starts with its first status', () => {
  const rest = { extracting: false, cycle: 1 };
  const steps: Step[] = [[1000, idle, idle], [1250, wash, idle], [11_250, rest, wash], [16_250, { extracting: true, cycle: 2 }, wash]];
  const first = { ...wash, start: 1250 };
  const second = { ...wash, start: 11_250 };
  assert.deepStrictEqual(track(...steps.slice(0, 2)).washes, [first, undefined]);
  assert.deepStrictEqual(track(...steps.slice(0, 3)).washes, [{ ...rest, start: 11_250 }, second]);
  assert.deepStrictEqual(track(...steps).washes, [{ extracting: true, cycle: 2, start: 16_250 }, second]);
  assert.deepStrictEqual(track(...steps, [17_000, idle, idle]).washes, [undefined, undefined]);
});

test('a flush that the app joined late has no start until the next phase', () => {
  const rest = { extracting: false, cycle: 1 };
  const joined = trackPulls(undefined, [wash], 1000);
  assert.deepStrictEqual(joined.washes, [undefined]);
  assert.deepStrictEqual(trackPulls(joined, [wash], 1250).washes, [undefined]);
  assert.deepStrictEqual(trackPulls(joined, [rest], 1250).washes, [{ ...rest, start: 1250 }]);
  assert.deepStrictEqual(trackPulls(joined, [rest], 9000).washes, [undefined]);
  assert.deepStrictEqual(trackPulls(track([1000, idle]), [wash], 9000).washes, [undefined]);
});

test('a wash keeps its start through a gap, unless a new program began', () => {
  const rest = { extracting: false, cycle: 1 };
  const seen = track([1000, idle], [1250, wash]);
  const start = [{ ...wash, start: 1250 }];
  assert.deepStrictEqual(trackPulls(seen, [wash], 9000).washes, start);
  assert.deepStrictEqual(trackPulls(seen, [rest], 12_000).washes, start);
  assert.deepStrictEqual(trackPulls(seen, [{ extracting: true, cycle: 2 }], 20_000).washes, start);
  assert.deepStrictEqual(trackPulls(seen, [idle], 20_000).washes, [undefined]);
  assert.deepStrictEqual(trackPulls(track([1000, idle], [1250, wash], [11_250, rest]), [wash], 20_000).washes, [undefined]);
  // A phase takes at most 20 s. After more, the same or a later one is from a new program.
  assert.deepStrictEqual(trackPulls(seen, [wash], 21_250).washes, start);
  assert.deepStrictEqual(trackPulls(seen, [wash], 23_000).washes, [undefined]);
  assert.deepStrictEqual(trackPulls(seen, [{ extracting: true, cycle: 2 }], 61_250).washes, start);
  assert.deepStrictEqual(trackPulls(seen, [{ extracting: true, cycle: 2 }], 63_000).washes, [undefined]);
});

test('an ended pull takes the duration of its own record only', () => {
  const finished: FinishedShot[] = [
    { button: 0, curve: [], group: 1, key: 'a', seconds: 0, start: 1600 },
    { button: 0, curve: [], group: 2, key: 'b', seconds: 0, start: 1000 },
  ];
  const shots = [asShot({ key: 'a', duration: 257 }), asShot({ key: 'b', duration: 301, incomplete: true })];
  assert.strictEqual(recordedSeconds({ start: 1250 }, 1, finished, shots), 25.7);
  assert.strictEqual(recordedSeconds({ start: 1250 }, 1, finished, []), undefined); // Not arrived yet, or deleted.
  assert.strictEqual(recordedSeconds({ start: 1250 }, 2, finished, shots), undefined);
  assert.strictEqual(recordedSeconds({ start: 30_000 }, 1, finished, shots), undefined); // The app only has the shot before.
});
