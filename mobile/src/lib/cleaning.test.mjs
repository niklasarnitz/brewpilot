import assert from 'node:assert/strict';
import test from 'node:test';
import { cleaningDue } from '@/lib/cleaning';

const machine = (...enabled) => ({ groups: enabled.map((on) => ({ enabled: on })) });
const counters = (reminders, sinceCleaning) => ({ reminders, sinceCleaning });

test('cleaning is due only when the machine says so', () => {
  assert.deepEqual(cleaningDue(machine(true, false)), []); // Not read yet.
  assert.deepEqual(cleaningDue(machine(true, false), counters([false, false], [214n, 0n])), []); // Reminder off.
  assert.deepEqual(cleaningDue(machine(true, false), counters([true, true], [214n, 300n])), ['214 shots since the last backflush']);
  assert.deepEqual(cleaningDue(machine(true, false), counters([true, false], [1n, 0n])), ['1 shot since the last backflush']);
});

test('with two groups it says which, or lists both', () => {
  const two = machine(true, true);
  assert.deepEqual(cleaningDue(two, counters([false, true], [99n, 214n])), ['Group 2 · 214 shots since the last backflush']);
  assert.equal(cleaningDue(two, counters([true, true], [100n, 214n])).length, 2);
});
