import test from 'node:test';
import assert from 'node:assert/strict';
import {
  calibrationPacket,
  decodeDoses,
  decodeHistory,
  dosesPacket,
  historyCursor,
  readHistory,
} from './protocol.ts';

const u16 = (v) => [v & 255, (v >> 8) & 255];
const u32 = (v) => [v & 255, (v >> 8) & 255, (v >> 16) & 255, v >>> 24];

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
  const extended = Uint8Array.of(2, ...status.slice(1), ...u16(1), ...u16(0x8000), ...u16(0), ...u16(5));
  assert.deepEqual(decodeDoses(extended).pulses, [65796, 2147484161, 9999, 327680]);
  assert.deepEqual(decodeDoses(extended).perLitre, [1950, 0]);
  assert.throws(() => decodeDoses(extended.slice(0, 20)));
  assert.deepEqual(
    decodeDoses(Uint8Array.of(...status.slice(0, 5), ...u16(10000), ...u16(65535), ...status.slice(9))).pulses,
    [10000, 65535, 9999, 0],
  );
});

test('doses: set-all write and calibration commands', () => {
  assert.deepEqual([...dosesPacket(255, [1, 256, 4660, 9999])], [1, 255, 1, 0, 0, 1, 0x34, 0x12, 0x0f, 0x27]);
  assert.deepEqual([...dosesPacket(1, [0, 10000, 65535, 0])], [1, 1, 0, 0, 16, 39, 255, 255, 0, 0]);
  assert.deepEqual([...dosesPacket(2, [0, 1, 65536, 4294967295])], [3, 2, ...u32(0), ...u32(1), ...u32(65536), ...u32(4294967295)]);
  for (const bad of [[0, 0, 0, 0], [-1, 1, 1, 1], [1, 1, 1, 4294967296], [1, 1, 1], [1.5, 1, 1, 1]])
    assert.throws(() => dosesPacket(1, bad));
  assert.throws(() => dosesPacket(0, [1, 1, 1, 1]));
  assert.throws(() => dosesPacket(256, [1, 1, 1, 1]));
  assert.deepEqual([...calibrationPacket(3, 'arm', 2)], [2, 3, 1, 2]);
  assert.deepEqual([...calibrationPacket(4, 'cancel', 0)], [2, 4, 0, 0]);
  assert.throws(() => calibrationPacket(1, 'arm', 0));
  assert.throws(() => calibrationPacket(1, 'arm', 3));
});

function record(seq, extra = {}) {
  const r = {
    unix: 0, boot: 3, uptime: 70000, group: 2, button: 1, outcome: 0, flags: 1,
    duration: 287, pulses: 410, target: 400, targetWeight: 360, weight: 365, correction: 12,
    ...extra,
  };
  return [
    ...u32(seq), ...u32(r.unix), ...u16(r.boot), ...u32(r.uptime), r.group, r.button, r.outcome,
    r.flags, ...u16(r.duration), ...u16(r.pulses), ...u16(r.target), ...u16(r.targetWeight),
    ...u16(r.weight), ...u16(r.correction),
  ];
}
const page = (boot, newest, records) =>
  Uint8Array.of(1, ...u16(boot), ...u32(newest), records.length, ...records.flat());

test('history: header, 30-byte records, signed weights and unknown weight', () => {
  const bytes = page(0x0102, 0x01020304, [
    record(0x01020304, { unix: 1765700000, uptime: 0x00012345, weight: -32768, correction: -5, flags: 2, button: 4, outcome: 2 }),
    record(9, { weight: 0xffff - 14 }),
  ]);
  const { boot, newest, records } = decodeHistory(bytes);
  assert.equal(boot, 258);
  assert.equal(newest, 0x01020304);
  assert.deepEqual(records[0], {
    seq: 0x01020304, unix: 1765700000, boot: 3, uptime: 0x12345, group: 2, button: 4, outcome: 2,
    byWeight: false, programming: true, duration: 287, pulses: 410, targetPulses: 400,
    targetWeight: 360, weight: null, correction: -5,
  });
  assert.equal(records[1].weight, -15);
  assert.equal(records[1].byWeight, true);
  assert.deepEqual(decodeHistory(page(1, 0, [])).records, []);
  assert.throws(() => decodeHistory(bytes.slice(0, -1)));
  assert.throws(() => decodeHistory(bytes.with(7, 3)));
  assert.throws(() => decodeHistory(page(1, 9, Array.from({ length: 9 }, (_, i) => record(i + 1)))));
  assert.throws(() => decodeHistory(page(1, 1, [record(1, { group: 0 })])));
  assert.throws(() => decodeHistory(page(1, 1, [record(1, { button: 5 })])));
  assert.deepEqual([...historyCursor(0x01020304)], [1, 4, 3, 2, 1]);
  assert.throws(() => historyCursor(-1));
});

// A fake firmware store: the cursor resets per connection and reads return up to 8 newer records.
function machine(seqs) {
  let cursor = 0;
  const writes = [];
  return {
    writes,
    write: async (packet) => {
      writes.push([...packet]);
      cursor = new DataView(packet.buffer).getUint32(1, true);
    },
    read: async () => page(5, seqs.at(-1) ?? 0, seqs.filter((s) => s > cursor).slice(0, 8).map((s) => record(s))),
  };
}

test('history: pages from the cursor until the newest record', async () => {
  const seqs = Array.from({ length: 20 }, (_, i) => i + 31);
  const m = machine(seqs);
  const all = await readHistory(m.read, m.write, 0);
  assert.deepEqual(all.records.map((r) => r.seq), seqs);
  assert.equal(all.newest, 50);
  assert.deepEqual(m.writes.map((w) => w[1]), [0, 38, 46]);

  const later = machine(seqs);
  assert.deepEqual((await readHistory(later.read, later.write, 48)).records.map((r) => r.seq), [49, 50]);
  const none = machine(seqs);
  const nothing = await readHistory(none.read, none.write, 50);
  assert.deepEqual(nothing.records, []);
  assert.equal(none.writes.length, 1);
  const empty = machine([]);
  assert.deepEqual(await readHistory(empty.read, empty.write, 0), { boot: 5, newest: 0, records: [] });
});
