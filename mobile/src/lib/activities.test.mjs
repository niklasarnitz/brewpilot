import test from 'node:test';
import assert from 'node:assert/strict';
import { decode } from '@/ble/protocol';
import { activitiesFor, writeBlock } from '@/lib/activities';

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
  assert.match(writeBlock({ online: true, busy: false, programOpen: true, reading: true }), /Program by weight is closed/);
  assert.match(writeBlock({ online: true, updating: true, busy: true, reading: true }), /firmware update/);
  assert.match(writeBlock({ online: true, busy: false, writing: true }), /current change/);
  assert.match(writeBlock({ online: true, busy: false, reading: true }), /Reading/);
  assert.equal(writeBlock({ online: true, busy: false }), undefined);
});
