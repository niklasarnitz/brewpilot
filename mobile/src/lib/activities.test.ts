import { test } from 'vitest';
import { programStates } from '@/ble/machine-settings';
import { decode } from '@/ble/protocol';
import type { Session } from '@/context/machine';
import { activitiesFor, armBlock, groupsInUse, isProgramActive, writeBlock } from '@/lib/activities';
import { assert } from '@/test/assert';

type Balance = NonNullable<Session['balance']>;
type Phase = Balance['groups'][number]['phase'];
const asSession = (part: Partial<Session>) => part as Session;
const asBalance = (part: Partial<Balance>) => part as Balance;

const programming = (flags: number, target: number) => activitiesFor(decode(Buffer.from([2, flags, 7, 7, target, 0, 0, 1, ...Buffer.alloc(12)])));

test('programming names the group only on a machine with two', () => {
  assert.deepStrictEqual(programming(0x20, 1), ['Programming dose']);
  assert.deepStrictEqual(programming(0x60, 1), ['Programming group 1']);
  assert.deepStrictEqual(programming(0x60, 2), ['Programming group 2']);
  assert.deepStrictEqual(programming(0x20, 3), ['Programming hot water']);
  assert.deepStrictEqual(programming(0x20, 0), []);
});

test('the reason for blocked buttons names the connection first, then the machine, then a write or read', () => {
  assert.match(writeBlock({ online: false, busy: true, reading: true }) ?? '', /is connected$/);
  assert.strictEqual(writeBlock({ online: true, busy: true, writing: true }), 'Available when the machine is idle');
  assert.match(writeBlock({ online: true, busy: true, programActive: true, reading: true }) ?? '', /Program by weight is finished/);
  assert.match(writeBlock({ online: true, updating: true, busy: true, reading: true }) ?? '', /firmware update/);
  assert.match(writeBlock({ online: true, busy: false, writing: true }) ?? '', /current change/);
  assert.match(writeBlock({ online: true, busy: false, reading: true }) ?? '', /Reading/);
  assert.strictEqual(writeBlock({ online: true, busy: false }), undefined);
});

const active = (balance?: Partial<Balance>) => isProgramActive(asSession({ balance: balance && asBalance(balance) }));

test('Program by weight blocks changes from Arm until its result is saved, not while its page is open', () => {
  assert.deepStrictEqual(programStates.filter((programState) => active({ programState })), ['armed', 'running', 'saving']);
  assert.strictEqual(active({ programState: 'armed', monitorLost: true }), false);
  assert.strictEqual(active(undefined), false);
});

const session = (flags: number, target: number) => asSession({
  balance: asBalance({}), snapshot: decode(Buffer.from([2, flags, 7, 7, target, 0, 0, 1, ...Buffer.alloc(12)])),
});

test('a refused Arm names keypad programming, else the general reason', () => {
  assert.strictEqual(armBlock(session(0x20, 0)), undefined);
  assert.match(armBlock(session(0x20, 1)) ?? '', /keypad is being programmed/);
  assert.match(armBlock(session(0x20, 3)) ?? '', /keypad is being programmed/);
  assert.strictEqual(armBlock(session(0x21, 0)), 'Available when the machine is idle');
  assert.match(armBlock({ ...session(0x20, 1), updating: { phase: 'download', version: '1.0.0' } }) ?? '', /firmware update/);
  assert.match(armBlock({ ...session(0x20, 1), balance: asBalance({ monitorLost: true }) }) ?? '', /is connected$/);
});

// Only the phase and the monitor state count here, so the other scale fields get neutral values.
const phases = (...names: Phase[]) => ({ groups: names.map((phase) => ({ link: 3, phase, grams: null })), monitorLost: false });

test('a group is in use from its tare to its final weight, or for a whole backflush', () => {
  const idle = { extracting: false, cycle: 0 };
  const pouring = { extracting: true, cycle: 0 };
  assert.strictEqual(groupsInUse(), 0);
  assert.strictEqual(groupsInUse([idle, idle], phases('idle', 'idle')), 0);
  assert.strictEqual(groupsInUse([pouring, idle]), 1);
  assert.strictEqual(groupsInUse([pouring, pouring], phases('running', 'idle')), 3);
  // The valve is closed while the scale tares and settles, and in the pauses of a backflush.
  for (const phase of ['taring', 'running', 'settling'] as const) assert.strictEqual(groupsInUse([idle, idle], phases('idle', phase)), 2);
  assert.strictEqual(groupsInUse([{ extracting: false, cycle: 3 }, idle]), 1);
  // A phase from before the updates stopped says nothing.
  assert.strictEqual(groupsInUse([idle, idle], { ...phases('running', 'idle'), monitorLost: true }), 0);
});
