import test from 'node:test';
import assert from 'node:assert/strict';
import { idleHint, writeBlock } from '@/lib/activities';

test('the reason for blocked buttons names the connection first, then the machine, then a read', () => {
  assert.match(writeBlock({ online: false, busy: true, reading: true }), /connection/);
  assert.equal(writeBlock({ online: true, busy: true, reading: true }), idleHint);
  assert.match(writeBlock({ online: true, busy: false, reading: true }), /Reading/);
  assert.equal(writeBlock({ online: true, busy: false }), undefined);
});
