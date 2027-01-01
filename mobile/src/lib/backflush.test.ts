import { test } from 'vitest';
import { washParts, washProgress } from '@/lib/backflush';
import { assert } from '@/test/assert';

const program = { pumpMs: 10_000, pauseMs: 5000, cycles: 5 };
const at = (cycle: number, extracting: boolean, phaseMs: number) => washProgress(program, { cycle, extracting }, { cycle, extracting }, phaseMs);

test('a backflush counts its flushes and the pauses between them', () => {
  assert.deepStrictEqual(at(1, true, 0), { done: 0, total: 70_000 });
  assert.deepStrictEqual(at(3, true, 4000), { done: 34_000, total: 70_000 });
  assert.deepStrictEqual(at(3, false, 1000), { done: 41_000, total: 70_000 });
});

test('a phase waits at its end for the next status', () => {
  assert.strictEqual(at(1, true, 12_000).done, 10_000);
  assert.strictEqual(at(1, false, 9000).done, 15_000);
  assert.strictEqual(at(5, true, 12_000).done, 70_000);
});

test('an earlier phase times the current one, within its limits', () => {
  const seen = { cycle: 2, extracting: true }; // Starts at 15 s.
  const current = { cycle: 3, extracting: true }; // 30 to 40 s.
  assert.strictEqual(washProgress(program, current, seen, 18_000).done, 33_000);
  assert.strictEqual(washProgress(program, current, seen, 14_000).done, 30_000);
  assert.strictEqual(washProgress(program, current, seen, 60_000).done, 40_000);
  assert.strictEqual(washProgress(program, current).done, 30_000); // The app saw none begin.
});

test('the bar ends with a flush', () => {
  const { flushes, pauses } = washParts({ pumpMs: 3000, pauseMs: 1000, cycles: 2 });
  assert.deepStrictEqual(flushes, [{ start: 0, width: 3 / 7 }, { start: 4 / 7, width: 3 / 7 }]);
  assert.deepStrictEqual(pauses, [{ start: 3 / 7, width: 1 / 7 }]);
  assert.deepStrictEqual(washParts({ pumpMs: 3000, pauseMs: 1000, cycles: 1 }), { flushes: [{ start: 0, width: 1 }], pauses: [] });
});
