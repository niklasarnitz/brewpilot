import { test } from 'vitest';
import { type decodeScaleActivity, programStates, selectScaleObservation } from '@/ble/machine-settings';
import { followRun, startRun } from '@/lib/program-progress';
import { placeScales, programScales, scaleReading } from '@/lib/scales';
import { assert } from '@/test/assert';

type Observation = ReturnType<typeof decodeScaleActivity>['groups'][number];

const off: Observation = { link: 0, phase: 'idle', grams: null };
const ready: Observation = { link: 3, phase: 'idle', grams: 0.2 };
const weighing: Observation = { link: 3, phase: 'running', grams: 21.4 };
const settling: Observation = { link: 3, phase: 'settling', grams: 36.2 };
const lost: Observation = { link: 4, phase: 'running', grams: null };
// The other group of a shared scale gets its connection, but no weight.
const withheld: Observation = { link: 3, phase: 'idle', grams: null };

test('no scale shows while none is in use', () => {
  for (const mode of [0, 2]) {
    assert.deepStrictEqual(placeScales([off, off], { mode, twoGroups: false }).groups, [undefined]);
    const { groups, shared } = placeScales([off, off], { mode, twoGroups: true, separate: false });
    assert.deepStrictEqual([...groups, shared], [undefined, undefined, undefined]);
    assert.deepStrictEqual(placeScales([off, off], { mode, twoGroups: true, separate: true }).groups, [undefined, undefined]);
  }
  // Brew by weight cannot pour without one, so there a missing scale shows.
  assert.deepStrictEqual(placeScales([off, off], { mode: 1, twoGroups: false }).groups, [off]);
});

test('one group shows its scale, also in a Program by weight session', () => {
  assert.deepStrictEqual(placeScales([ready, off], { mode: 1, twoGroups: false }), { groups: [ready] });
  assert.deepStrictEqual(placeScales([weighing, off], { mode: 0, twoGroups: false }), { groups: [weighing] });
});

test('a shared scale shows at the group weighing with it, else once for both', () => {
  const shared = { mode: 1, twoGroups: true, separate: false };
  assert.deepStrictEqual(placeScales([ready, ready], shared), { groups: [undefined, undefined], shared: ready });
  assert.deepStrictEqual(placeScales([withheld, weighing], shared), { groups: [undefined, weighing], shared: undefined });
  assert.deepStrictEqual(placeScales([settling, withheld], shared), { groups: [settling, undefined], shared: undefined });
  assert.deepStrictEqual(placeScales([lost, { ...withheld, link: 4 }], shared), { groups: [lost, undefined], shared: undefined });
});

test('two scales show at their own groups, also with one lost', () => {
  const two = { mode: 1, twoGroups: true, separate: true };
  assert.deepStrictEqual(placeScales([weighing, ready], two), { groups: [weighing, ready] });
  assert.deepStrictEqual(placeScales([lost, weighing], two), { groups: [lost, weighing] });
});

test('until the app knows whether there are two scales, only one that weighs shows', () => {
  const unknown = { mode: 1, twoGroups: true };
  assert.deepStrictEqual(placeScales([ready, ready], unknown), { groups: [undefined, undefined], shared: undefined });
  assert.deepStrictEqual(placeScales([weighing, ready], unknown).groups, [weighing, undefined]);
});

test('a weight shows only while its scale and its updates are live', () => {
  assert.deepStrictEqual(scaleReading(weighing), { label: 'Scale connected', grams: 21.4, lost: false });
  assert.deepStrictEqual(scaleReading({ ...lost, grams: 12 }), { label: 'Scale signal lost', grams: null, lost: true });
  assert.deepStrictEqual(scaleReading({ ...weighing, monitorLost: true }), { label: 'Scale updates unavailable', grams: null, lost: false });
  assert.strictEqual(scaleReading().grams, null);
  assert.match(scaleReading(off, false).label, /^No scale paired/);
});

const two = { twoGroups: true, separate: true, starting: false };
const labels = ({ readings }: ReturnType<typeof programScales>) => readings.map(({ name, label, grams }) => [name, label, grams]);

test('Program by weight shows two scales by group and says which group has none', () => {
  const both = programScales({ groups: [ready, { ...ready, grams: 180 }] }, two);
  assert.deepStrictEqual(labels(both), [['Group 1', 'Scale connected', 0.2], ['Group 2', 'Scale connected', 180]]);
  assert.strictEqual(both.missing, undefined);
  const second = programScales({ groups: [{ ...off, link: 1 }, ready] }, two);
  assert.deepStrictEqual(labels(second), [['Group 1', 'Searching for the scale…', null], ['Group 2', 'Scale connected', 0.2]]);
  assert.strictEqual(second.missing, 'Group 1 has no scale connected. Only group 2 can program a dose.');
  assert.strictEqual(programScales({ groups: [ready, lost] }, two).missing, 'Group 2 has no scale connected. Only group 1 can program a dose.');
  assert.strictEqual(programScales({ groups: [off, off] }, two).missing, undefined);
  assert.deepStrictEqual(labels(programScales({ groups: [off, off] }, { ...two, starting: true })),
    [['Group 1', 'Starting…', null], ['Group 2', 'Starting…', null]]);
  const stale = programScales({ groups: [ready, off], monitorLost: true }, two);
  assert.deepStrictEqual(stale.readings.map(({ label }) => label), ['Scale updates unavailable', 'Scale updates unavailable']);
  assert.strictEqual(stale.missing, undefined);
});

test('Program by weight shows one unnamed scale for one group or a shared scale', () => {
  const one = [[undefined, 'Scale connected', 0.2]];
  assert.deepStrictEqual(labels(programScales({ groups: [ready, off] }, { twoGroups: false, starting: false })), one);
  assert.deepStrictEqual(labels(programScales({ groups: [ready, ready] }, { ...two, separate: false })), one);
  assert.deepStrictEqual(labels(programScales({ groups: [withheld, weighing] }, { ...two, separate: false })), [[undefined, 'Scale connected', 21.4]]);
  assert.deepStrictEqual(labels(programScales(undefined, two)), [[undefined, 'Scale updates unavailable', null]]);
});

test('the shot takes its weight from the group that runs it, not from the other scale', () => {
  let run = startRun({ state: 'armed', own: false });
  const follow = (state: (typeof programStates)[number], groups: Observation[]) => {
    const { phase, grams } = selectScaleObservation({ groups });
    run = followRun(run, { state, own: false, phase, grams });
    return run.last;
  };
  const other = { ...ready, grams: 180 };
  assert.strictEqual(follow('running', [other, weighing]), 21.4);
  assert.strictEqual(follow('running', [other, lost]), 21.4);
  assert.strictEqual(follow('saving', [other, settling]), 36.2);
  assert.strictEqual(follow('saving', [other, { ...ready, grams: 36.4 }]), 36.2);
});
