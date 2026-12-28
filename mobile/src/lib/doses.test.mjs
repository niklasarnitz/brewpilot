import assert from 'node:assert/strict';
import test from 'node:test';
import { doseAmount, doseSummary, PartlySaved, runningTarget, saveDose } from '@/lib/doses';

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

test('amounts have the unit of their mode', () => {
  assert.deepEqual([doseAmount(0, 1), doseAmount(0, 2100), doseAmount(0, 12_000)], ['1 pulse', '2100 pulses', '12,000 pulses']);
  assert.deepEqual([doseAmount(1, 360), doseAmount(1, 1), doseAmount(2, 12_345)], ['36.0 g', '0.1 g', '12.345 s']);
});

test('the list shows a key with its name, position, weight and amount', () => {
  const none = { amount: 0, tenths: 0, flow: 0 };
  const stored = {
    mode: 0, doseState: 'loaded', targets: [2100, 4200, 0, 4000], names: ['Espresso', 'Double', '  ', 'Right double'],
    weighed: [none, { amount: 4200, tenths: 360, flow: 10_000 }, none, none],
  };
  assert.deepEqual(doseSummary(stored, 0, true), { name: 'Espresso', detail: 'Left single', amount: '2100 pulses' });
  assert.deepEqual(doseSummary(stored, 1, true), { name: 'Double', detail: 'Left double · ≈ 36.0 g', amount: '4200 pulses' });
  // A remembered weight needs fresh settings, and Brew by weight has none.
  assert.equal(doseSummary(stored, 1, false).detail, 'Left double');
  assert.equal(doseSummary({ ...stored, mode: 1 }, 1, true).detail, 'Left double');
  // Without a name or named like its key, the key is not repeated.
  assert.deepEqual(doseSummary(stored, 2, true), { name: 'Right single', detail: '', amount: 'Not set' });
  assert.deepEqual(doseSummary(stored, 3, true), { name: 'Right double', detail: '', amount: '4000 pulses' });
  // Unreadable or not yet read.
  for (const settings of [undefined, { ...stored, doseState: 'unavailable' }])
    assert.deepEqual(doseSummary(settings, 0, true), { name: 'Left single', detail: '', amount: '' });
});

function recorder(failing) {
  const log = [];
  const write = (name) => async (...args) => {
    log.push([name, ...args]);
    if (name === failing) throw new Error('busy');
  };
  return { log, commands: { setTargets: write('setTargets'), setName: write('setName') } };
}
const stored = { revision: 7, targets: [1, 2, 3, 4] };

test('a key saves only what changed, and keeps the targets of the others', async () => {
  const { log, commands } = recorder();
  await saveDose(commands, stored, 1, { target: 20 });
  await saveDose(commands, stored, 1, { name: '' });
  await saveDose(commands, stored, 0, { target: 0, name: 'Ristretto' });
  assert.deepEqual(log, [
    ['setTargets', 7, [1, 20, 3, 4]], ['setName', 1, ''], ['setTargets', 7, [0, 2, 3, 4]], ['setName', 0, 'Ristretto'],
  ]);
});

test('a half-finished save says what was saved', async () => {
  const amount = recorder('setTargets');
  await assert.rejects(saveDose(amount.commands, stored, 0, { target: 5, name: 'A' }), { message: 'busy' });
  assert.equal(amount.log.length, 1); // The name was not written either.

  const name = recorder('setName');
  await assert.rejects(saveDose(name.commands, stored, 0, { target: 5, name: 'A' }), (error) =>
    error instanceof PartlySaved && /amount was saved, the name was not/.test(error.message) && error.cause.message === 'busy');
  await assert.rejects(saveDose(name.commands, stored, 0, { name: 'A' }), { message: 'busy' });
});
