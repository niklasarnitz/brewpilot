import test from 'node:test';
import assert from 'node:assert/strict';
import { programStates } from '@/ble/machine-settings';
import { decode } from '@/ble/protocol';
import { activitiesFor, armBlock, isProgramActive, writeBlock } from '@/lib/activities';

test('programming names the group only on a machine with two', () => {
  const programming = (flags, target) => activitiesFor(decode(Buffer.from([2, flags, 7, 7, target, 0, 0, 1, ...Buffer.alloc(12)])));
  assert.deepEqual(programming(0x20, 1), ['Programming dose']);
  assert.deepEqual(programming(0x60, 1), ['Programming group 1']);
  assert.deepEqual(programming(0x60, 2), ['Programming group 2']);
  assert.deepEqual(programming(0x20, 3), ['Programming hot water']);
  assert.deepEqual(programming(0x20, 0), []);
});

test('the reason for blocked buttons names the connection first, then the machine, then a write or read', () => {
  assert.match(writeBlock({ online: false, busy: true, reading: true }), /connection/);
  assert.equal(writeBlock({ online: true, busy: true, writing: true }), 'Available when the machine is idle');
  assert.match(writeBlock({ online: true, busy: true, programActive: true, reading: true }), /Program by weight is finished/);
  assert.match(writeBlock({ online: true, updating: true, busy: true, reading: true }), /firmware update/);
  assert.match(writeBlock({ online: true, busy: false, writing: true }), /current change/);
  assert.match(writeBlock({ online: true, busy: false, reading: true }), /Reading/);
  assert.equal(writeBlock({ online: true, busy: false }), undefined);
});

test('Program by weight blocks changes from Arm until its result is saved, not while its page is open', () => {
  const active = (balance) => isProgramActive({ balance });
  assert.deepEqual(programStates.filter((programState) => active({ programState })), ['armed', 'running', 'saving']);
  assert.equal(active({ programState: 'armed', monitorLost: true }), false);
  assert.equal(active(undefined), false);
});

test('a refused Arm names keypad programming, else the general reason', () => {
  const session = (flags, target) => ({
    balance: {}, snapshot: decode(Buffer.from([2, flags, 7, 7, target, 0, 0, 1, ...Buffer.alloc(12)])),
  });
  assert.equal(armBlock(session(0x20, 0)), undefined);
  assert.match(armBlock(session(0x20, 1)), /keypad is being programmed/);
  assert.match(armBlock(session(0x20, 3)), /keypad is being programmed/);
  assert.equal(armBlock(session(0x21, 0)), 'Available when the machine is idle');
  assert.match(armBlock({ ...session(0x20, 1), updating: {} }), /firmware update/);
  assert.match(armBlock({ ...session(0x20, 1), balance: { monitorLost: true } }), /connection/);
});
