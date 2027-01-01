import { test } from 'vitest';
import { closesAt } from '@/lib/program-progress';
import { progressParts } from '@/lib/progress';
import { assert } from '@/test/assert';

test('the bar leaves room behind the target and shows the drip from where the valve closed', () => {
  assert.deepStrictEqual(progressParts(null, 360), { fill: 0, drip: 0, target: 1 / 1.15 });
  assert.deepStrictEqual(progressParts(-12, 360), { fill: 0, drip: 0, target: 1 / 1.15 });
  const pouring = progressParts(180, 360, closesAt(360));
  assert.ok(Math.abs(pouring.fill - 180 / 414) < 1e-12);
  assert.strictEqual(pouring.drip, 0);
  // 42 g closes at 40 g: a shot that lands on its target dripped 2 g.
  const landed = progressParts(420, 420, closesAt(420));
  assert.ok(Math.abs(landed.fill - 400 / 483) < 1e-12);
  assert.ok(Math.abs(landed.drip - 20 / 483) < 1e-12);
  assert.ok(Math.abs(landed.fill + landed.drip - landed.target) < 1e-12);
  // Far past the target the bar rescales so that fill and drip stay within its width.
  const over = progressParts(500, 360, closesAt(360));
  assert.strictEqual(over.fill + over.drip, 1);
  assert.strictEqual(over.target, 360 / 500);
});

test('without a known drip the bar has one part', () => {
  assert.deepStrictEqual(progressParts(500, 400), { fill: 1, drip: 0, target: 0.8 });
});

test('without room the bar ends at the target', () => {
  assert.deepStrictEqual(progressParts(100, 200, undefined, 1), { fill: 0.5, drip: 0, target: 1 });
  assert.strictEqual(progressParts(200, 200, undefined, 1).fill, 1);
  assert.strictEqual(progressParts(203, 200, undefined, 1).fill, 1);
});
