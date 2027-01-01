import test from 'node:test';
import assert from 'node:assert/strict';
import { placeScales, scaleReading } from '@/lib/scales';

const off = { link: 0, phase: 'idle', grams: null };
const ready = { link: 3, phase: 'idle', grams: 0.2 };
const weighing = { link: 3, phase: 'running', grams: 21.4 };
const settling = { link: 3, phase: 'settling', grams: 36.2 };
const lost = { link: 4, phase: 'running', grams: null };
// The other group of a shared scale gets its connection, but no weight.
const withheld = { link: 3, phase: 'idle', grams: null };

test('no scale shows while none is in use', () => {
  for (const mode of [0, 2]) {
    assert.deepEqual(placeScales([off, off], { mode, twoGroups: false }).groups, [undefined]);
    const { groups, shared } = placeScales([off, off], { mode, twoGroups: true, separate: false });
    assert.deepEqual([...groups, shared], [undefined, undefined, undefined]);
    assert.deepEqual(placeScales([off, off], { mode, twoGroups: true, separate: true }).groups, [undefined, undefined]);
  }
  // Brew by weight cannot pour without one, so there a missing scale shows.
  assert.deepEqual(placeScales([off, off], { mode: 1, twoGroups: false }).groups, [off]);
});

test('one group shows its scale, also in a Program by weight session', () => {
  assert.deepEqual(placeScales([ready, off], { mode: 1, twoGroups: false }), { groups: [ready] });
  assert.deepEqual(placeScales([weighing, off], { mode: 0, twoGroups: false }), { groups: [weighing] });
});

test('a shared scale shows at the group weighing with it, else once for both', () => {
  const shared = { mode: 1, twoGroups: true, separate: false };
  assert.deepEqual(placeScales([ready, ready], shared), { groups: [undefined, undefined], shared: ready });
  assert.deepEqual(placeScales([withheld, weighing], shared), { groups: [undefined, weighing], shared: undefined });
  assert.deepEqual(placeScales([settling, withheld], shared), { groups: [settling, undefined], shared: undefined });
  assert.deepEqual(placeScales([lost, { ...withheld, link: 4 }], shared), { groups: [lost, undefined], shared: undefined });
});

test('two scales show at their own groups, also with one lost', () => {
  const two = { mode: 1, twoGroups: true, separate: true };
  assert.deepEqual(placeScales([weighing, ready], two), { groups: [weighing, ready] });
  assert.deepEqual(placeScales([lost, weighing], two), { groups: [lost, weighing] });
});

test('until the app knows whether there are two scales, only one that weighs shows', () => {
  const unknown = { mode: 1, twoGroups: true };
  assert.deepEqual(placeScales([ready, ready], unknown), { groups: [undefined, undefined], shared: undefined });
  assert.deepEqual(placeScales([weighing, ready], unknown).groups, [weighing, undefined]);
});

test('a weight shows only while its scale and its updates are live', () => {
  assert.deepEqual(scaleReading(weighing), { label: 'Scale connected', grams: 21.4, lost: false });
  assert.deepEqual(scaleReading({ ...lost, grams: 12 }), { label: 'Scale signal lost', grams: null, lost: true });
  assert.deepEqual(scaleReading({ ...weighing, monitorLost: true }), { label: 'Scale updates unavailable', grams: null, lost: false });
  assert.equal(scaleReading().grams, null);
  assert.match(scaleReading(off, false).label, /^No scale paired/);
});
