import assert from 'node:assert/strict';
import test from 'node:test';
import { recordedSeconds, trackPulls } from '@/lib/pulls';

const idle = { extracting: false, cycle: 0 };
const pull = { extracting: true, cycle: 0 };
const wash = { extracting: true, cycle: 1 };
// Repeats each step's groups every 250 ms until the next step, as the machine does.
function run(...steps) {
  let state;
  for (const [i, [from, ...groups]] of steps.entries()) {
    for (let at = from; at < (steps[i + 1]?.[0] ?? from + 1); at += 250) state = trackPulls(state, groups, at);
  }
  return state.pulls;
}

test('a pull starts with its first status, and each group has its own', () => {
  assert.deepEqual(run([1000, idle, idle], [1250, pull, idle], [1750, pull, pull]), [{ start: 1250 }, { start: 1750 }]);
});

test('a finished pull keeps its time for a minute or until the next pull or wash', () => {
  const shot = [[1000, idle], [1250, pull], [8250, idle]];
  assert.deepEqual(run(...shot), [{ start: 1250, end: 8250 }]);
  assert.deepEqual(run(...shot, [68_000, idle]), [{ start: 1250, end: 8250 }]);
  assert.deepEqual(run(...shot, [68_250, idle]), [undefined]);
  assert.deepEqual(run(...shot, [10_000, pull]), [{ start: 10_000 }]);
  assert.deepEqual(run(...shot, [10_000, wash]), [undefined]);
});

test('a flush shorter than a shot leaves no time', () => {
  assert.deepEqual(run([1000, idle], [1250, pull], [6000, idle]), [undefined]);
  assert.deepEqual(run([1000, idle], [1250, pull], [6250, idle]), [{ start: 1250, end: 6250 }]);
});

test('a pull whose start or end the app missed has no time', () => {
  const states = (...steps) => steps.reduce((state, [at, group]) => trackPulls(state, [group], at), undefined).pulls;
  assert.deepEqual(states([1000, pull], [1250, pull]), [undefined]);
  assert.deepEqual(states([1000, idle], [5000, pull], [5250, pull]), [undefined]);
  assert.deepEqual(states([1000, idle], [1250, pull], [9000, idle]), [undefined]);
});

test('an ended pull takes the duration of its own record only', () => {
  const finished = [{ key: 'a', group: 1, start: 1600 }, { key: 'b', group: 2, start: 1000 }];
  const shots = [{ key: 'a', duration: 257 }, { key: 'b', duration: 301, incomplete: true }];
  assert.equal(recordedSeconds({ start: 1250 }, 1, finished, shots), 25.7);
  assert.equal(recordedSeconds({ start: 1250 }, 1, finished, []), undefined); // Not arrived yet, or deleted.
  assert.equal(recordedSeconds({ start: 1250 }, 2, finished, shots), undefined);
  assert.equal(recordedSeconds({ start: 30_000 }, 1, finished, shots), undefined); // The app only has the shot before.
});
