import assert from 'node:assert/strict';
import { mkdtempSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { DatabaseSync } from 'node:sqlite';
import test from 'node:test';
import { createShotHistory } from './shot-history.ts';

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
  const start = { t: 2900, grams: 4.1, pulses: 18 };
  const overlap = { t: 3200, grams: 5.2, pulses: 22 };
  const end = { t: 4600, grams: 8.4, pulses: 40 };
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
  db.close();

  db = new DatabaseSync(path);
  const restored = await createShotHistory(adapter(db));
  for (const machine of ['summary-first', 'capture-first']) {
    await restored.merge(machine, [{ ...summary, curve: [] }]);
    assert.deepEqual(await restored.load(machine), [
      storeKey({ ...summary, time: 100, curve: [start, overlap, end] }),
    ]);
  }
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
