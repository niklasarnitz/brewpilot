import test from 'node:test';
import assert from 'node:assert/strict';
import { writeBlock } from '@/lib/activities';

test('the reason for blocked buttons names the connection first, then the machine, then a write or read', () => {
  assert.match(writeBlock({ online: false, busy: true, reading: true }), /connection/);
  assert.equal(writeBlock({ online: true, busy: true, writing: true }), 'Available when the machine is idle');
  assert.match(writeBlock({ online: true, busy: false, writing: true }), /current change/);
  assert.match(writeBlock({ online: true, busy: false, reading: true }), /Reading/);
  assert.equal(writeBlock({ online: true, busy: false }), undefined);
});
