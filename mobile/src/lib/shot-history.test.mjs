import assert from 'node:assert/strict';
import { mkdtempSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { DatabaseSync } from 'node:sqlite';
import test from 'node:test';
import { createShotHistory } from './shot-history.ts';
import { MachineCommandRejected } from './machine-commands.ts';
import { readLiveSamples, readShotSummaries } from './shot-protocol.ts';
import { shotSync } from './shot-sync.ts';

// Run the store's SQL on SQLite without loading Expo's native runtime in Node.
function adapter(db) {
  return {
    async execAsync(sql) { db.exec(sql); },
    async getAllAsync(sql, ...params) { return db.prepare(sql).all(...params); },
    async withExclusiveTransactionAsync(task) {
      db.exec('BEGIN IMMEDIATE');
      try {
        await task({
          async getFirstAsync(sql, ...params) { return db.prepare(sql).get(...params) ?? null; },
          async runAsync(sql, ...params) { return db.prepare(sql).run(...params); },
        });
        db.exec('COMMIT');
      } catch (error) {
        db.exec('ROLLBACK');
        throw error;
      }
    },
  };
}

const summary = {
  id: '9007199254740993', boot: 4, seq: 19, uptime: 135, time: null, group: 1, button: 0,
  outcome: 0, byWeight: true, programming: false, duration: 257, pulses: 134,
  targetPulses: 0, targetWeight: 360, weight: 364, correction: 7,
};
const storeKey = (shot) => ({ ...shot, key: shot.id });

test('overlapping history merges by opaque ID and never drops older rows or another machine’s shots', async (t) => {
  const db = new DatabaseSync(':memory:');
  t.after(() => db.close());
  const history = await createShotHistory(adapter(db));
  // Distinct IDs that share all legacy matching fields and cannot round-trip as JS numbers.
  const older = { ...summary, id: '9007199254740992', time: 10 };
  const otherMachine = { ...summary, weight: 221 };
  await history.merge('hardware-a', [older, summary]);
  await history.merge('hardware-b', [otherMachine]);
  await history.merge('hardware-a', [{ ...summary, time: 20 }]);
  assert.deepEqual(await history.load('hardware-a'), [storeKey({ ...summary, time: 20 }), storeKey(older)]);
  assert.deepEqual(await history.load('hardware-b'), [storeKey(otherMachine)]);
});

test('a capture survives both merge orders, overlapping samples and a database reopen', async (t) => {
  const dir = mkdtempSync(join(tmpdir(), 'brewpilot-history-'));
  const path = join(dir, 'shots.db');
  let db = new DatabaseSync(path);
  t.after(() => {
    if (db.isOpen) db.close();
    rmSync(dir, { recursive: true, force: true });
  });
  const history = await createShotHistory(adapter(db));
  const start = { index: '8', t: 2900, grams: 4.1, pulses: 18 };
  const overlap = { index: '9', t: 3200, grams: 5.2, pulses: 22 };
  const end = { index: '10', t: 3200, grams: 8.4, pulses: 40 };
  const capture = {
    ...summary, seq: null, outcome: null, weight: 55, time: 100,
    curve: [start, { ...overlap, grams: null }],
  };
  for (const [machine, first, second] of [
    ['summary-first', summary, capture], ['capture-first', capture, summary],
  ]) {
    await Promise.all([history.merge(machine, [first]), history.merge(machine, [second])]);
    await history.merge(machine, [{ ...capture, curve: [overlap, end] }]);
    assert.deepEqual(await history.load(machine), [storeKey({ ...summary, time: 100, curve: [start, overlap, end] })]);
  }
  await history.merge('pending', [{ id: summary.id, curve: [start, overlap, end] }]);
  assert.deepEqual(await history.load('pending'), []);
  db.close();

  db = new DatabaseSync(path);
  const restored = await createShotHistory(adapter(db));
  for (const machine of ['summary-first', 'capture-first']) {
    await restored.merge(machine, [{ ...summary, curve: [] }]);
    assert.deepEqual(await restored.load(machine), [
      storeKey({ ...summary, time: 100, curve: [start, overlap, end] }),
    ]);
  }
  await restored.merge('pending', [summary]);
  assert.deepEqual(await restored.load('pending'), [storeKey({ ...summary, curve: [start, overlap, end] })]);
});

test('opening an existing name-keyed database keeps its curves without assigning them to a hardware ID', async (t) => {
  const db = new DatabaseSync(':memory:');
  t.after(() => db.close());
  db.exec(`CREATE TABLE shots (
    machine TEXT NOT NULL, key TEXT NOT NULL, data TEXT NOT NULL, PRIMARY KEY (machine, key)
  )`);
  const legacy = JSON.stringify({ ...summary, key: '4-19', curve: [{ t: 700, grams: 1.3, pulses: 4 }] });
  db.prepare('INSERT INTO shots VALUES (?, ?, ?)').run('same-name', '4-19', legacy);
  const history = await createShotHistory(adapter(db));
  assert.deepEqual(await history.load('same-name'), []);
  await history.merge('same-name', [summary]);
  assert.deepEqual(await history.load('same-name'), [storeKey(summary)]);
  assert.equal(db.prepare('SELECT data FROM shots WHERE machine = ?').get('same-name').data, legacy);
});

function summaries(next, ids = [], fault = 0) {
  const bytes = new Uint8Array(2 + ids.length * 38);
  const view = new DataView(bytes.buffer);
  bytes.set([next, fault]);
  for (const [i, id] of ids.entries()) {
    const at = 2 + i * 38;
    view.setUint32(at, 19 + i, true);
    view.setUint32(at + 4, 1765700000, true);
    view.setUint16(at + 8, 4, true);
    view.setUint32(at + 10, 135, true);
    bytes.set([i % 2 + 1, 0, 0, 1], at + 14);
    view.setUint16(at + 18, 257, true);
    view.setInt16(at + 26, 364, true);
    view.setBigUint64(at + 30, id, true);
  }
  return bytes;
}

function livePage(id, active, first, end, times) {
  const bytes = new Uint8Array(25 + times.length * 14);
  const view = new DataView(bytes.buffer);
  view.setBigUint64(0, id, true);
  bytes[8] = Number(active);
  view.setBigUint64(9, first, true);
  view.setBigUint64(17, end, true);
  for (const [i, time] of times.entries()) {
    const at = 25 + i * 14;
    view.setBigUint64(at, BigInt(time), true);
    view.setUint32(at + 8, time / 5, true);
    view.setInt16(at + 12, i ? -32768 : -13, true);
  }
  return bytes;
}

test('resume live pages through handover and rediscover only the group whose shot changed', async (t) => {
  const db = new DatabaseSync(':memory:');
  t.after(() => db.close());
  const store = await createShotHistory(adapter(db));
  const sync = shotSync('hardware-a', store);
  const { signal } = new AbortController();
  const a = 0xfedcba9876543210n;
  const b = a + 1n;
  const c = a + 2n;
  const d = a + 3n;
  const first = 0x20000000000001n;
  const observed = [];
  const exchange = (...pages) => async (op, payload) => {
    assert.equal(op, 6);
    const view = new DataView(payload.buffer);
    observed.push([payload[0], view.getBigUint64(1, true), view.getBigUint64(9, true)]);
    const page = pages.shift();
    if (page instanceof Error) throw page;
    return page;
  };
  const ble = exchange(livePage(a, true, first, first + 4n, [5400, 5650]), livePage(b, true, 0n, 1n, [0]));
  assert.equal((await sync.livePage(ble, 1, signal)).more, true);
  await sync.livePage(ble, 2, signal);
  assert.deepEqual(await store.load('hardware-a'), []); // Captures alone are not history entries.

  const disconnected = new Error('Link lost');
  await assert.rejects(sync.livePage(exchange(disconnected), 2, signal), disconnected);
  const wifi = exchange(
    livePage(a, false, first + 2n, first + 4n, [5900, 6150]),
    new MachineCommandRejected(4), livePage(c, true, 0n, 1n, [0]),
    livePage(b, true, 1n, 2n, [250]),
  );
  assert.equal((await sync.livePage(wifi, 1, signal)).closed, true);
  await sync.livePage(wifi, 1, signal);
  await sync.livePage(wifi, 2, signal);
  assert.deepEqual(observed, [
    [1, 0n, 0n], [2, 0n, 0n], [2, b, 1n], [1, a, first + 2n], [1, a, first + 4n], [1, 0n, 0n], [2, b, 1n],
  ]);
  assert.equal(sync.windows.get(1).id, c);
  const slots = [];
  const history = async (op, payload) => {
    assert.equal(op, 5);
    slots.push(payload[0]);
    return payload[0] === 0 ? summaries(6, [a, b, d], 1) : summaries(20);
  };
  assert.deepEqual(await sync.history(history, signal), { changed: true, fault: true });
  const shots = await store.load('hardware-a');
  assert.equal(shots[0].time, 1765700000000);
  assert.deepEqual(shots.find((shot) => shot.id === a.toString()).curve, [
    { index: '9007199254740993', t: 5400, pulses: 1080, grams: -1.3 },
    { index: '9007199254740994', t: 5650, pulses: 1130, grams: null },
    { index: '9007199254740995', t: 5900, pulses: 1180, grams: -1.3 },
    { index: '9007199254740996', t: 6150, pulses: 1230, grams: null },
  ]);
  assert.deepEqual(shots.find((shot) => shot.id === b.toString()).curve, [
    { index: '0', t: 0, pulses: 0, grams: -1.3 }, { index: '1', t: 250, pulses: 50, grams: -1.3 },
  ]);
  assert.equal(shots.find((shot) => shot.id === d.toString()).curve, undefined);
  assert.deepEqual(await sync.history(history, signal), { changed: false, fault: true });
  assert.deepEqual(slots, [0, 6, 0, 6]);
  await sync.livePage(exchange(livePage(c, false, 1n, 2n, [2750])), 1, signal);
  await store.remove('hardware-a', a.toString());
  assert.deepEqual(await sync.history(history, signal), { changed: false, fault: true });
  assert.deepEqual((await store.load('hardware-a')).map((shot) => shot.id), [d.toString(), b.toString()]);
});

test('reject malformed history pages and live cursors', async () => {
  const { signal } = new AbortController();
  await assert.rejects(readShotSummaries(async () => summaries(0), signal), /history page/);
  await assert.rejects(readShotSummaries(async () => summaries(20, [0n]), signal), /summary identity/);
  await assert.rejects(readLiveSamples(async () => livePage(2n, true, 1n, 2n, [0]), 1, 1n, 1n), /live shot cursor/);
  await assert.rejects(readLiveSamples(async () => livePage(2n, true, 1n, 2n, []), 1, 2n, 1n), /live shot cursor/);
});
