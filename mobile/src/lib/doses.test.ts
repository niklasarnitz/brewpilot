import { expect, test } from 'vitest';
import type { MachineSettings } from '@/ble/machine-settings';
import { doseAmount, type DoseSettings, doseSummary, PartlySaved, runningTarget, saveDose } from '@/lib/doses';
import { assert } from '@/test/assert';

const settings = (mode: number, doseState: MachineSettings['doseState'] = 'loaded') => ({ mode, doseState, targets: [360, 0, 28_000, 0] });
const dose = (button: string, target = 0) => ({ button, target, taring: false });

test('the running dose ends at its pulses, weight or time', () => {
  assert.deepStrictEqual(runningTarget(dose('Left single', 600), settings(0), false), { unit: 'pulses', amount: 600 });
  assert.deepStrictEqual(runningTarget(dose('Left single'), settings(1), false), { unit: 'grams', amount: 360 });
  assert.deepStrictEqual(runningTarget(dose('Right single'), settings(2), false), { unit: 'time', amount: 28_000 });
});

test('the weight of the cup is no progress until the tare is done', () => {
  assert.strictEqual(runningTarget({ ...dose('Left single'), taring: true }, settings(1), false), undefined);
  assert.strictEqual(runningTarget({ ...dose('Left single'), taring: false }, settings(1), false)?.amount, 360);
});

test('without a target there is nothing to reach', () => {
  for (const mode of [0, 1, 2]) {
    for (const button of ['Continuous', 'Continuous held', 'Backflush', 'None', 'Left double'])
      assert.strictEqual(runningTarget(dose(button), settings(mode), false), undefined);
  }
  assert.strictEqual(runningTarget(dose('Left single'), settings(0), false), undefined); // The machine reports none while it learns.
  assert.strictEqual(runningTarget(dose('Right single'), settings(2), true), undefined);
  assert.strictEqual(runningTarget(dose('Right single'), settings(2, 'unavailable'), false), undefined);
  assert.strictEqual(runningTarget(dose('Right single'), undefined, false), undefined);
});

test('amounts have the unit of their mode', () => {
  assert.deepStrictEqual([doseAmount(0, 1), doseAmount(0, 2100), doseAmount(0, 12_000)], ['1 pulse', '2100 pulses', '12,000 pulses']);
  assert.deepStrictEqual([doseAmount(1, 360), doseAmount(1, 1), doseAmount(2, 12_345)], ['36.0 g', '0.1 g', '12.345 s']);
});

test('the list shows a key with its name, position, weight and amount', () => {
  const none = { amount: 0, tenths: 0, flow: 0 };
  const stored: DoseSettings = {
    mode: 0, doseState: 'loaded', targets: [2100, 4200, 0, 4000], names: ['Espresso', 'Double', '  ', 'Right double'],
    weighed: [none, { amount: 4200, tenths: 360, flow: 10_000 }, none, none],
  };
  assert.deepStrictEqual(doseSummary(stored, 0, true), { name: 'Espresso', detail: 'Left single', amount: '2100 pulses' });
  assert.deepStrictEqual(doseSummary(stored, 1, true), { name: 'Double', detail: 'Left double · ≈ 36.0 g', amount: '4200 pulses' });
  // A remembered weight needs fresh settings, and Brew by weight has none.
  assert.strictEqual(doseSummary(stored, 1, false).detail, 'Left double');
  assert.strictEqual(doseSummary({ ...stored, mode: 1 }, 1, true).detail, 'Left double');
  // Without a name or named like its key, the key is not repeated.
  assert.deepStrictEqual(doseSummary(stored, 2, true), { name: 'Right single', detail: '', amount: 'Not set' });
  assert.deepStrictEqual(doseSummary(stored, 3, true), { name: 'Right double', detail: '', amount: '4000 pulses' });
  // Unreadable or not yet read.
  for (const settings of [undefined, { ...stored, doseState: 'unavailable' as const }])
    assert.deepStrictEqual(doseSummary(settings, 0, true), { name: 'Left single', detail: '', amount: '' });
});

function recorder(failing?: string) {
  const log: unknown[][] = [];
  const write = (name: string) => async (...args: unknown[]) => {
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
  assert.deepStrictEqual(log, [
    ['setTargets', 7, [1, 20, 3, 4]], ['setName', 1, ''], ['setTargets', 7, [0, 2, 3, 4]], ['setName', 0, 'Ristretto'],
  ]);
});

test('a half-finished save says what was saved', async () => {
  const amount = recorder('setTargets');
  await expect(saveDose(amount.commands, stored, 0, { target: 5, name: 'A' })).rejects.toMatchObject({ message: 'busy' });
  assert.strictEqual(amount.log.length, 1); // The name was not written either.

  const name = recorder('setName');
  const failure: unknown = await saveDose(name.commands, stored, 0, { target: 5, name: 'A' }).then(() => undefined, (error: unknown) => error);
  assert.instanceOf(failure, PartlySaved);
  assert.match(failure.message, /amount was saved, the name was not/);
  assert.instanceOf(failure.cause, Error);
  assert.strictEqual(failure.cause.message, 'busy');
  await expect(saveDose(name.commands, stored, 0, { name: 'A' })).rejects.toMatchObject({ message: 'busy' });
});
