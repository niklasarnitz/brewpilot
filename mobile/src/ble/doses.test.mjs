import test from 'node:test';
import assert from 'node:assert/strict';
import {
  calibrationPacket,
  decodeDoses,
  dosesPacket,
} from './protocol.ts';

const u16 = (v) => [v & 255, (v >> 8) & 255];

test('doses: little-endian targets in button order and per-group calibration', () => {
  const status = Uint8Array.of(1, 7, 0, 2, 1, ...u16(260), ...u16(513), ...u16(9999), ...u16(0), ...u16(1950), ...u16(0));
  assert.deepEqual(decodeDoses(status), {
    id: 7,
    result: 0,
    calibration: 'running',
    group: 1,
    pulses: [260, 513, 9999, 0],
    perLitre: [1950, 0],
  });
  assert.throws(() => decodeDoses(status.slice(0, 16)));
  assert.throws(() => decodeDoses(status.with(0, 2)));
  assert.throws(() => decodeDoses(status.with(2, 4)));
  assert.throws(() => decodeDoses(status.with(3, 6)));
  assert.throws(() => decodeDoses(status.with(4, 3)));
  // A dose learned on the machine can exceed what the app may write.
  assert.deepEqual(
    decodeDoses(Uint8Array.of(...status.slice(0, 5), ...u16(10000), ...u16(65535), ...status.slice(9))).pulses,
    [10000, 65535, 9999, 0],
  );
});

test('doses: set-all write and calibration commands', () => {
  assert.deepEqual([...dosesPacket(255, [1, 256, 4660, 9999])], [1, 255, 1, 0, 0, 1, 0x34, 0x12, 0x0f, 0x27]);
  for (const bad of [[0, 1, 1, 1], [1, 1, 1, 10000], [1, 1, 1], [1.5, 1, 1, 1]])
    assert.throws(() => dosesPacket(1, bad));
  assert.throws(() => dosesPacket(0, [1, 1, 1, 1]));
  assert.throws(() => dosesPacket(256, [1, 1, 1, 1]));
  assert.deepEqual([...calibrationPacket(3, 'arm', 2)], [2, 3, 1, 2]);
  assert.deepEqual([...calibrationPacket(4, 'cancel', 0)], [2, 4, 0, 0]);
  assert.throws(() => calibrationPacket(1, 'arm', 0));
  assert.throws(() => calibrationPacket(1, 'arm', 3));
});
