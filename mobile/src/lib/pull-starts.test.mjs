import test from 'node:test';
import assert from 'node:assert/strict';
import { trackPulls } from './pull-starts.ts';

const idle = { extracting: false, cycle: 0 };
const pull = { extracting: true, cycle: 0 };
const run = (...steps) => steps.reduce((state, [at, ...groups]) => trackPulls(state, groups, at), undefined).starts;

test('a pull starts with its first status, ends with the first idle one, and each group has its own', () => {
  assert.deepEqual(run([1000, idle, idle], [1250, pull, idle], [1500, pull, idle], [1750, pull, pull]), [1250, 1750]);
  assert.deepEqual(run([1000, idle], [1250, pull], [1500, idle]), [undefined]);
  assert.deepEqual(run([1000, idle], [1250, pull], [1500, idle], [1750, pull]), [1750]);
});

test('a pull the app did not see start has no start', () => {
  assert.deepEqual(run([1000, pull], [1250, pull]), [undefined]);
  assert.deepEqual(run([1000, idle], [5000, pull], [5250, pull]), [undefined]);
  assert.deepEqual(run([1000, idle], [1250, pull], [5000, pull]), [undefined]);
});

test('cleaning cycles are not pulls', () => {
  assert.deepEqual(run([1000, idle], [1250, { extracting: true, cycle: 1 }]), [undefined]);
});
