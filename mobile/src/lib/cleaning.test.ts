import { test } from 'vitest';
import type { MachineCounters } from '@/ble/machine-settings';
import type { Snapshot } from '@/ble/protocol';
import { cleaningDue } from '@/lib/cleaning';
import { assert } from '@/test/assert';

const asGroup = (part: Partial<Snapshot['groups'][number]>) => part as Snapshot['groups'][number];
const machine = (...enabled: boolean[]) => ({ groups: enabled.map((on) => asGroup({ enabled: on })) });
const counters = (reminders: MachineCounters['reminders'], sinceCleaning: MachineCounters['sinceCleaning']) => ({ reminders, sinceCleaning });

test('cleaning is due only when the machine says so', () => {
  assert.deepStrictEqual(cleaningDue(machine(true, false)), []); // Not read yet.
  assert.deepStrictEqual(cleaningDue(machine(true, false), counters([false, false], [214n, 0n])), []); // Reminder off.
  assert.deepStrictEqual(cleaningDue(machine(true, false), counters([true, true], [214n, 300n])), ['214 shots since the last backflush']);
  assert.deepStrictEqual(cleaningDue(machine(true, false), counters([true, false], [1n, 0n])), ['1 shot since the last backflush']);
});

test('with two groups it says which, or lists both', () => {
  const two = machine(true, true);
  assert.deepStrictEqual(cleaningDue(two, counters([false, true], [99n, 214n])), ['Group 2 · 214 shots since the last backflush']);
  assert.strictEqual(cleaningDue(two, counters([true, true], [100n, 214n])).length, 2);
});
