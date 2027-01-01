import test from 'node:test';
import assert from 'node:assert/strict';
import { runningTarget } from '@/lib/doses';

const settings = (mode, doseState = 'loaded') => ({ mode, doseState, targets: [360, 0, 28_000, 0] });
const dose = (button, target = 0) => ({ button, target });

test('the running dose ends at its pulses, weight or time', () => {
  assert.deepEqual(runningTarget(dose('Left single', 600), settings(0), false), { unit: 'pulses', amount: 600 });
  assert.deepEqual(runningTarget(dose('Left single'), settings(1), false), { unit: 'grams', amount: 360 });
  assert.deepEqual(runningTarget(dose('Right single'), settings(2), false), { unit: 'time', amount: 28_000 });
});

test('the weight of the cup is no progress until the tare is done', () => {
  assert.equal(runningTarget({ ...dose('Left single'), taring: true }, settings(1), false), undefined);
  assert.equal(runningTarget({ ...dose('Left single'), taring: false }, settings(1), false)?.amount, 360);
});

test('without a target there is nothing to reach', () => {
  for (const mode of [0, 1, 2]) {
    for (const button of ['Continuous', 'Continuous held', 'Backflush', 'None', 'Left double'])
      assert.equal(runningTarget(dose(button), settings(mode), false), undefined);
  }
  assert.equal(runningTarget(dose('Left single'), settings(0), false), undefined); // The machine reports none while it learns.
  assert.equal(runningTarget(dose('Right single'), settings(2), true), undefined);
  assert.equal(runningTarget(dose('Right single'), settings(2, 'unavailable'), false), undefined);
  assert.equal(runningTarget(dose('Right single'), undefined, false), undefined);
});
