import assert from 'node:assert/strict';
import { mkdtempSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { DatabaseSync } from 'node:sqlite';
import test from 'node:test';
import { MachineCommandRejected } from '@/lib/machine-commands';
import { applyShotChanges, createShotHistory, listShots } from '@/lib/shot-history';
import { readLiveSamples, readShotSummaries } from '@/lib/shot-protocol';
import { shotSync } from '@/lib/shot-sync';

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
const namespace = 0xFEDCBA9876543210n;
const nextNamespace = namespace + 1n;
const keyFor = (id, ns = namespace) => `${ns}:${id}`;
const storeKey = (shot) => ({ ...shot, key: keyFor(shot.id) });
const listed = (shots) => shots.filter((shot) => !shot.deleted);
const deleted = (id, seq, ns = namespace) => ({ key: keyFor(id, ns), deleted: true, boot: seq === null ? null : 4, seq });

test('overlapping history merges by opaque ID and never drops older rows or another machine’s shots', async (t) => {
  const db = new DatabaseSync(':memory:');
  t.after(() => db.close());
  const history = await createShotHistory(adapter(db));
  // Distinct IDs that share all legacy matching fields and cannot round-trip as JS numbers.
  const older = { ...summary, id: '9007199254740992', time: 10 };
  const otherMachine = { ...summary, weight: 221 };
  await history.merge('hardware-a', namespace, [older, summary]);
  await history.merge('hardware-b', namespace, [otherMachine]);
  await history.merge('hardware-a', namespace, [{ ...summary, time: 20 }]);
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
    await Promise.all([history.merge(machine, namespace, [first]), history.merge(machine, namespace, [second])]);
    await history.merge(machine, namespace, [{ ...capture, curve: [overlap, end] }]);
    assert.deepEqual(await history.load(machine), [storeKey({ ...summary, time: 100 })]);
    assert.deepEqual(await history.curve(machine, keyFor(summary.id)), [start, overlap, end]);
  }
  await history.merge('pending', namespace, [{ id: summary.id, curve: [start, overlap, end] }]);
  assert.deepEqual(await history.load('pending'), []);
  db.close();

  db = new DatabaseSync(path);
  const restored = await createShotHistory(adapter(db));
  for (const machine of ['summary-first', 'capture-first']) {
    await restored.merge(machine, namespace, [{ ...summary, curve: [] }]);
    assert.deepEqual(await restored.load(machine), [storeKey({ ...summary, time: 100 })]);
    assert.deepEqual(await restored.curve(machine, keyFor(summary.id)), [start, overlap, end]);
  }
  await restored.merge('pending', namespace, [summary]);
  assert.deepEqual(await restored.load('pending'), [storeKey(summary)]);
  assert.deepEqual(await restored.curve('pending', keyFor(summary.id)), [start, overlap, end]);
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
  const unnamespaced = { ...summary, weight: 199 };
  db.prepare('INSERT INTO shot_history VALUES (?, ?, ?)').run('same-name', summary.id, JSON.stringify(unnamespaced));
  await history.merge('same-name', namespace, [summary]);
  const rows = new Map((await history.load('same-name')).map((row) => [row.key, row]));
  assert.deepEqual(rows.get(summary.id), { ...unnamespaced, key: summary.id });
  assert.deepEqual(rows.get(keyFor(summary.id)), storeKey(summary));
  assert.equal(db.prepare('SELECT data FROM shots WHERE machine = ?').get('same-name').data, legacy);
});

function summaries(next, ids = [], fault = 0, ns = namespace) {
  const bytes = new Uint8Array(10 + ids.length * 38);
  const view = new DataView(bytes.buffer);
  view.setBigUint64(0, ns, true);
  bytes.set([next, fault], 8);
  for (const [i, id] of ids.entries()) {
    const at = 10 + i * 38;
    view.setUint32(at, 19 + i, true);
    view.setUint32(at + 4, 1_765_700_000, true);
    view.setUint16(at + 8, 4, true);
    view.setUint32(at + 10, 135, true);
    bytes.set([i % 2 + 1, 0, 0, 1], at + 14);
    view.setUint16(at + 18, 257, true);
    view.setInt16(at + 26, 364, true);
    view.setBigUint64(at + 30, id, true);
  }
  return bytes;
}

function livePage(id, active, first, end, times, ns = namespace) {
  const bytes = new Uint8Array(33 + times.length * 14);
  const view = new DataView(bytes.buffer);
  view.setBigUint64(0, ns, true);
  view.setBigUint64(8, id, true);
  bytes[16] = Number(active);
  view.setBigUint64(17, first, true);
  view.setBigUint64(25, end, true);
  for (const [i, time] of times.entries()) {
    const at = 33 + i * 14;
    view.setBigUint64(at, BigInt(time), true);
    view.setUint32(at + 8, time / 5, true);
    view.setInt16(at + 12, i ? -32_768 : -13, true);
  }
  return bytes;
}

test('resume live pages through handover and rediscover only the group whose shot changed', async (t) => {
  const db = new DatabaseSync(':memory:');
  t.after(() => db.close());
  const store = await createShotHistory(adapter(db));
  let visible = await store.load('hardware-a');
  let updates = 0;
  t.after(store.subscribe((id, changes) => {
    if (id !== 'hardware-a') return;
    visible = applyShotChanges(visible, changes);
    updates++;
  }));
  const sync = shotSync('hardware-a', store);
  const { signal } = new AbortController();
  const a = 0xFEDCBA9876543210n;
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
  const partial = await store.load('hardware-a');
  assert.deepEqual(visible, partial);
  assert.equal(updates, 1); // No visible row for the sub-five-second group 2 capture.
  assert.deepEqual(partial.map(({ key, incomplete }) => [key, incomplete]), [[keyFor(a), true]]);

  const disconnected = new Error('Link lost');
  await assert.rejects(sync.livePage(exchange(disconnected), 2, signal), disconnected);
  const wifi = exchange(
    livePage(a, false, first + 2n, first + 4n, [5900, 6150]),
    new MachineCommandRejected(4), livePage(c, true, 0n, 1n, [0]),
    livePage(b, true, 1n, 2n, [250]),
  );
  assert.equal((await sync.livePage(wifi, 1, signal)).refresh, true);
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
  assert.deepEqual(await sync.history(history, signal), { fault: true });
  const shots = await store.load('hardware-a');
  assert.deepEqual(visible, shots);
  assert.equal(shots[0].time, 1_765_700_000_000);
  assert.deepEqual(await store.curve('hardware-a', keyFor(a)), [
    { index: '9007199254740993', t: 5400, pulses: 1080, grams: -1.3 },
    { index: '9007199254740994', t: 5650, pulses: 1130, grams: null },
    { index: '9007199254740995', t: 5900, pulses: 1180, grams: -1.3 },
    { index: '9007199254740996', t: 6150, pulses: 1230, grams: null },
  ]);
  assert.deepEqual(await store.curve('hardware-a', keyFor(b)), [
    { index: '0', t: 0, pulses: 0, grams: -1.3 }, { index: '1', t: 250, pulses: 50, grams: -1.3 },
  ]);
  assert.equal(await store.curve('hardware-a', keyFor(d)), undefined);
  assert.ok(shots.every((shot) => !('curve' in shot)));
  const beforeRepeat = visible;
  assert.deepEqual(await sync.history(history, signal), { fault: true });
  assert.equal(visible, beforeRepeat); // Identical summaries publish nothing.
  assert.deepEqual(slots, [0, 6, 0, 6]);
  await sync.livePage(exchange(livePage(c, false, 1n, 2n, [2750])), 1, signal);
  await store.remove('hardware-a', keyFor(a));
  assert.deepEqual(await sync.history(history, signal), { fault: true });
  assert.deepEqual(visible, await store.load('hardware-a'));
  assert.deepEqual(listed(visible).map((shot) => shot.id), [d.toString(), b.toString()]);
  assert.deepEqual(visible.filter((shot) => shot.deleted), [deleted(a, 19)]);
});

test('a running shot keeps its start after the machine has overwritten it', async (t) => {
  const db = new DatabaseSync(':memory:');
  t.after(() => db.close());
  const sync = shotSync('hardware-a', await createShotHistory(adapter(db)));
  const times = Array.from({ length: 180 }, (_, i) => i * 250); // 45 s; the machine keeps 32 s.
  for (let first = 0; first < times.length; first += 12) {
    const page = livePage(7n, true, BigInt(first), BigInt(first + 12), times.slice(first, first + 12));
    await sync.livePage(async () => page, 1, new AbortController().signal);
  }
  assert.deepEqual(sync.windows.get(1).curve.map((sample) => sample.t), times);
});

test('a weighed curve continues to the settled weight and stays until the next pull', async (t) => {
  const db = new DatabaseSync(':memory:');
  t.after(() => db.close());
  const store = await createShotHistory(adapter(db));
  const sync = shotSync('hardware-a', store);
  const { signal } = new AbortController();
  const poll = (id, active, first, times) =>
    sync.livePage(async () => livePage(id, active, BigInt(first), BigInt(first + times.length), times), 1, signal, 1);
  const settle = (t, grams, phase = 'settling') =>
    sync.settle([{ phase, grams }, { phase: 'idle', grams: null }], sync.windows.get(1).start + t);

  await poll(7n, true, 0, [0, 5500]);
  settle(5600, 30, 'running');
  settle(5700, 34.5); // The app can see the scale settle before it reads the closing sample.
  assert.deepEqual(sync.finished(), []);
  await poll(7n, false, 2, [5750]);
  settle(6000, 35.2);
  settle(6500, 36.4);
  settle(6600, null);
  settle(9000, 0, 'idle'); // The cup is gone.
  const [shot] = sync.finished();
  assert.deepEqual([shot.group, shot.button, shot.seconds], [1, 1, 5.75]);
  assert.deepEqual(shot.curve.slice(3), [
    { t: 6000, grams: 35.2, pulses: 1150, index: '3', settling: true },
    { t: 6500, grams: 36.4, pulses: 1150, index: '4', settling: true },
  ]);

  await poll(7n, false, 3, []);
  settle(7000, 36.5);
  await poll(7n, false, 3, []);
  await poll(7n, false, 3, []);
  const [saved] = await store.load('hardware-a');
  assert.equal(saved.key, shot.key);
  const curve = await store.curve('hardware-a', saved.key);
  assert.deepEqual(curve, sync.finished()[0].curve);
  assert.deepEqual(curve.map(({ index }) => index), ['0', '1', '2', '3', '4', '5']);
  assert.equal(saved.duration, 57); // The settling time is not part of the pour.

  const next = [new MachineCommandRejected(4), livePage(8n, true, 0n, 1n, [0])];
  await sync.livePage(async () => {
    const page = next.shift();
    if (page instanceof Error) throw page;
    return page;
  }, 1, signal, 1);
  assert.deepEqual(sync.finished(), []);
  await poll(8n, false, 1, [1200]);
  assert.deepEqual(sync.finished(), []); // A flush leaves no chart.
});

test('reject malformed history pages and live cursors', async () => {
  const { signal } = new AbortController();
  await assert.rejects(readShotSummaries(async () => summaries(0), signal), /history page/);
  await assert.rejects(readShotSummaries(async () => summaries(20, [0n]), signal), /summary identity/);
  await assert.rejects(readShotSummaries(async () => summaries(20, [], 0, 0n), signal), /namespace/);
  await assert.rejects(readShotSummaries(async () => summaries(20, [1n, 2n, 3n, 4n, 5n, 6n]), signal), /history page/);
  await assert.rejects(readLiveSamples(async () => livePage(2n, true, 1n, 2n, [0]), 1, 1n, 1n), /live shot cursor/);
  await assert.rejects(readLiveSamples(async () => livePage(2n, true, 1n, 2n, []), 1, 2n, 1n), /live shot cursor/);
});

test('uptime estimates use an anchor from the same boot only', async (t) => {
  const db = new DatabaseSync(':memory:');
  t.after(() => db.close());
  const store = await createShotHistory(adapter(db));
  const sync = shotSync('hardware-a', store);
  const page = summaries(20, [1n, 2n, 3n]);
  const view = new DataView(page.buffer);
  view.setUint32(52, 0, true);
  view.setUint32(58, 75, true); // Same boot, 60 seconds before the anchor.
  view.setUint32(90, 0, true);
  view.setUint16(94, 3, true); // Different boot; uptime alone gives no wall time.
  await sync.history(async () => page, new AbortController().signal);
  const rows = await store.load('hardware-a');
  assert.deepEqual(rows.map(({ time, estimatedTime }) => [time, estimatedTime]), [
    [1_765_700_000_000, undefined], [1_765_699_940_000, true], [null, undefined],
  ]);
});

test('erase with reused IDs restarts every cursor and isolates prior curves and tombstones', async (t) => {
  const db = new DatabaseSync(':memory:');
  t.after(() => db.close());
  const store = await createShotHistory(adapter(db));
  let visible = await store.load('hardware-a');
  t.after(store.subscribe((id, changes) => {
    if (id === 'hardware-a') visible = applyShotChanges(visible, changes);
  }));
  const sync = shotSync('hardware-a', store);
  const { signal } = new AbortController();
  const a = BigInt(summary.id);
  const b = a + 1n;
  const live = (ns, id, times) => async (op, payload) => {
    assert.equal(op, 6);
    const cursor = new DataView(payload.buffer);
    const first = cursor.getBigUint64(9, true);
    if (first) assert.equal(cursor.getBigUint64(1, true), id);
    return livePage(id, true, first, BigInt(times.length), times.slice(Number(first)), ns);
  };
  await sync.livePage(live(namespace, a, [0, 5250]), 1, signal);
  await sync.livePage(live(namespace, b, [0, 5400]), 2, signal);
  assert.deepEqual(visible, await store.load('hardware-a'));
  assert.deepEqual(visible.map(({ group }) => group).toSorted(), [1, 2]);
  await sync.history(async () => summaries(20, [a, b]), signal);
  await store.remove('hardware-a', keyFor(b));

  const indices = [];
  const replacement = live(nextNamespace, a, [0, 5500, 6000]);
  assert.equal((await sync.livePage(async (op, payload) => {
    indices.push(new DataView(payload.buffer).getBigUint64(9, true));
    return replacement(op, payload);
  }, 1, signal)).refresh, true);
  assert.deepEqual(indices, [2n, 0n]);
  await sync.livePage(async (op, payload) => {
    assert.equal(new DataView(payload.buffer).getBigUint64(1, true), 0n);
    return live(nextNamespace, b, [0, 5600])(op, payload);
  }, 2, signal);

  await assert.rejects(sync.history(async (_, payload) => payload[0] === 0
    ? summaries(5, [a], 0, nextNamespace)
    : summaries(20, [b], 0, namespace), signal), /namespace changed/);
  let rows = new Map((await store.load('hardware-a')).map((row) => [row.key, row]));
  assert.equal(rows.get(keyFor(a, nextNamespace)).incomplete, true);
  await sync.history(async () => summaries(20, [a, b], 0, nextNamespace), signal);
  assert.deepEqual(visible, await store.load('hardware-a'));
  rows = new Map(visible.map((row) => [row.key, row]));
  assert.equal(listed(visible).length, 3);
  assert.deepEqual((await store.curve('hardware-a', keyFor(a))).map(({ t }) => t), [0, 5250]);
  assert.deepEqual((await store.curve('hardware-a', keyFor(a, nextNamespace))).map(({ t }) => t), [0, 5500, 6000]);
  assert.equal(rows.get(keyFor(b, nextNamespace)).outcome, 0);
  assert.deepEqual(rows.get(keyFor(b)), deleted(b, 20));
});

test('committed deltas from concurrent groups, a late summary and deletion agree with a full load', async (t) => {
  const db = new DatabaseSync(':memory:');
  t.after(() => db.close());
  const store = await createShotHistory(adapter(db));
  const machine = 'hardware-a';
  const a = { id: '19', group: 1, start: 10_000, curve: [{ t: 5500, pulses: 83, grams: null }] };
  const b = { id: '2', group: 2, start: 8000, curve: [{ t: 6500, pulses: 101, grams: 12.7 }] };
  await store.merge(machine, namespace, [a]);
  let visible = await store.load(machine);
  t.after(store.subscribe((owner, changes) => {
    if (owner === machine) visible = applyShotChanges(visible, changes);
  }));
  const finalA = { ...summary, id: a.id, time: 100, group: 1 };
  await Promise.all([
    store.merge(machine, namespace, [b]),
    store.merge(machine, namespace, [finalA]),
    store.merge('hardware-b', namespace, [{ ...summary, id: a.id, time: 99_999 }]),
  ]);
  assert.deepEqual(visible, await store.load(machine));
  assert.deepEqual(visible.map(({ key, time }) => [key, time]), [[keyFor(b.id), 14_500], [keyFor(a.id), 100]]);
  await Promise.all([
    store.discardCapture(machine, namespace, a.id), // A late capture cleanup cannot erase a summary.
    store.remove(machine, keyFor(b.id)),
    store.merge(machine, namespace, [{ ...summary, id: b.id, group: 2, time: 20_000 }]),
  ]);
  assert.deepEqual(visible, await store.load(machine));
  assert.deepEqual(listed(visible).map(({ key }) => key), [keyFor(a.id)]);
  await store.merge(machine, nextNamespace, [b]);
  await store.discardCapture(machine, nextNamespace, b.id);
  assert.deepEqual(visible, await store.load(machine));
  assert.deepEqual(listed(visible).map(({ key }) => key), [keyFor(a.id)]);
});

test('a reopened capture merges a retained suffix, uses its observed time and can be deleted before settlement', async (t) => {
  const dir = mkdtempSync(join(tmpdir(), 'brewpilot-orphan-'));
  const path = join(dir, 'shots.db');
  let db = new DatabaseSync(path);
  t.after(() => { if (db.isOpen) db.close(); rmSync(dir, { recursive: true, force: true }); });
  let store = await createShotHistory(adapter(db));
  const a = BigInt(summary.id);
  const b = a + 1n;
  const start = 1_765_700_001_000;
  const seed = { start, group: 1, curve: [{ t: 5500, index: '8', grams: 8.1, pulses: 30 }] };
  await store.merge('hardware-a', namespace, [{ ...seed, id: String(a) }, { ...seed, id: String(b) }]);
  db.close();
  db = new DatabaseSync(path);
  store = await createShotHistory(adapter(db));
  const { signal } = new AbortController();
  const sync = shotSync('hardware-a', store);
  await sync.livePage(async () => livePage(a, false, 19n, 21n, [7150, 7400]), 1, signal);
  let rows = await store.load('hardware-a');
  const capture = rows.find(({ key }) => key === keyFor(a));
  assert.equal(capture.incomplete, true);
  assert.equal(capture.time, start + 7400);
  assert.deepEqual((await store.curve('hardware-a', keyFor(a))).map(({ index }) => index), ['8', '19', '20']);
  await store.remove('hardware-a', keyFor(b));

  const page = summaries(20, [a, b]);
  const view = new DataView(page.buffer);
  view.setUint32(14, 0, true); // First record has no SNTP clock.
  view.setUint16(28, 74, true);
  await sync.history(async () => page, signal);
  rows = await store.load('hardware-a');
  assert.deepEqual(rows[1], deleted(b, 20)); // It was deleted before the machine had numbered it.
  assert.equal(rows.length, 2);
  assert.equal(rows[0].time, start + 7400);
  assert.equal(rows[0].estimatedTime, true);
  assert.equal(rows[0].incomplete, undefined);
  view.setUint32(14, 1_765_701_234, true);
  await sync.history(async () => page, signal);
  view.setUint32(14, 0, true);
  await sync.history(async () => page, signal);
  assert.equal((await store.load('hardware-a'))[0].time, 1_765_701_234_000);
});

test('an aborted in-flight selection cannot write to either machine', async (t) => {
  const db = new DatabaseSync(':memory:');
  t.after(() => db.close());
  const store = await createShotHistory(adapter(db));
  const first = shotSync('hardware-a', store);
  const replacement = shotSync('hardware-b', store);
  const abort = new AbortController();
  const reply = Promise.withResolvers();
  const pending = first.history(() => reply.promise, abort.signal);
  abort.abort();
  await replacement.history(async () => summaries(20, [1n]), new AbortController().signal);
  reply.resolve(summaries(20, [2n]));
  await assert.rejects(pending, { name: 'AbortError' });
  assert.deepEqual(await store.load('hardware-a'), []);
  assert.deepEqual((await store.load('hardware-b')).map(({ key }) => key), [keyFor(1n)]);
});

test('a curve that is missing, unreadable or deleted is none, and unreadable shots do not block the list or a sync', async (t) => {
  const db = new DatabaseSync(':memory:');
  t.after(() => db.close());
  const store = await createShotHistory(adapter(db));
  const curve = [{ t: 0, index: '0', grams: 1, pulses: 0 }];
  const save = (id, data) => db.prepare('INSERT INTO shot_history VALUES (?, ?, ?)').run('hardware-a', keyFor(id), data);
  save('1', '{"outcome":0,"curve":[{');
  save('2', JSON.stringify({ ...summary, id: '2', curve: 'x' }));
  save('3', JSON.stringify({ id: '3', curve: null }));
  save('4', JSON.stringify({ ...summary, id: '4' }));
  save('6', '{"id":"6"}');
  save('7', '5');
  assert.deepEqual((await store.load('hardware-a')).map(({ id }) => id), ['2', '4']);
  for (const id of ['1', '2', '3', '4', '5', '6', '7']) assert.equal(await store.curve('hardware-a', keyFor(id)), undefined);
  for (const id of ['6', '7']) await store.merge('hardware-a', namespace, [{ id, curve }]);
  assert.deepEqual(await store.curve('hardware-a', keyFor('6')), curve);
  // A flush is dropped whatever its row holds, a shot with a summary never.
  save('8', '{"curve":[{');
  save('9', '{}');
  for (const id of ['4', '6', '7', '8', '9']) await store.discardCapture('hardware-a', namespace, id);
  assert.deepEqual(db.prepare('SELECT shot_id FROM shot_history ORDER BY shot_id').all().map((row) => row.shot_id),
    ['1', '2', '3', '4'].map((id) => keyFor(id)));
  await store.merge('hardware-a', namespace, ['1', '2', '3'].map((id) => ({ ...summary, id, curve })));
  for (const id of ['1', '2', '3']) assert.deepEqual(await store.curve('hardware-a', keyFor(id)), curve);
  await store.remove('hardware-a', keyFor('2'));
  assert.equal(await store.curve('hardware-a', keyFor('2')), undefined);
  // A curve that arrives late neither brings the shot back nor drops its number.
  await store.merge('hardware-a', namespace, [{ id: '2', curve }]);
  await store.discardCapture('hardware-a', namespace, '2');
  assert.deepEqual((await store.load('hardware-a')).filter((shot) => shot.deleted), [deleted('2', 19)]);
});

const sample = (i) => ({ t: 5000 + i * 250, index: String(i), grams: i, pulses: i });

test('an open shot is a new object whenever its curve grows, and only then', async (t) => {
  const db = new DatabaseSync(':memory:');
  t.after(() => db.close());
  const store = await createShotHistory(adapter(db));
  await store.merge('hardware-a', namespace, [{ id: '1', curve: [sample(0)] }, { ...summary, id: '2', curve: [sample(0)] }]);
  let visible = await store.load('hardware-a');
  t.after(store.subscribe((_, changes) => { visible = applyShotChanges(visible, changes); }));
  const find = (id) => visible.find(({ key }) => key === keyFor(id));
  for (const id of ['1', '2']) {
    const open = find(id);
    const other = find(id === '1' ? '2' : '1');
    await store.merge('hardware-a', namespace, [{ id, curve: [sample(1)] }]);
    assert.notEqual(find(id), open);
    assert.equal(find(id === '1' ? '2' : '1'), other);
    assert.equal((await store.curve('hardware-a', keyFor(id))).length, 2);
  }
});

// Lists shots as [boot, number, what]: 'deleted', 'watched' without a number, or nothing for a normal one.
const numbered = (ns, ...shots) => shots.map(([boot, seq, what], i) => ({
  key: keyFor((BigInt(boot) << 32n) + BigInt(i + 1), ns), boot, seq: what === 'watched' ? null : seq,
  ...(what === 'deleted' ? { deleted: true } : { time: i }),
}));
const gaps = (...shots) => {
  const { missing } = listShots(shots.toReversed());
  return shots.flatMap(({ key, seq }) => missing.has(key) ? [[seq, missing.get(key)]] : []);
};

test('a jump in the numbers is a gap before the newer shot, shots before the first one are not', () => {
  assert.deepEqual(gaps(), []);
  assert.deepEqual(gaps(...numbered(namespace, [4, 7])), []);
  assert.deepEqual(gaps(...numbered(namespace, [4, 7], [4, 8], [5, 21], [5, 22], [5, 24])), [[21, 12], [24, 1]]);
});

test('two groups can finish in another order than they started', () => {
  assert.deepEqual(gaps(...numbered(namespace, [4, 7], [4, 9], [4, 8], [4, 10])), []);
});

test('deleted shots are not missing, and a gap needs a listed shot on both sides', () => {
  assert.deepEqual(gaps(...numbered(namespace, [4, 7], [4, 8, 'deleted'], [4, 9])), []);
  assert.deepEqual(gaps(...numbered(namespace, [4, 7], [4, 10, 'deleted'], [4, 14])), [[14, 5]]);
  assert.deepEqual(gaps(...numbered(namespace, [4, 7], [4, 8], [4, 12, 'deleted'])), []);
  assert.deepEqual(gaps(...numbered(namespace, [4, 2, 'deleted'], [4, 7], [4, 8])), []);
});

test('a shot the app watched without getting its number is not missing', () => {
  assert.deepEqual(gaps(...numbered(namespace, [4, 7], [4, 0, 'watched'], [5, 9])), []);
  assert.deepEqual(gaps(...numbered(namespace, [4, 7], [4, 0, 'watched'], [5, 11], [5, 0, 'watched'])), [[11, 2]]);
});

test('numbers that start again or repeat never make a gap', () => {
  const erased = numbered(nextNamespace, [1, 3], [1, 5]);
  assert.deepEqual(gaps(...numbered(namespace, [4, 90], [4, 91]), ...erased), [[5, 1]]);
  // The machine lost power before it saved 20 and 21, and used the numbers again.
  assert.deepEqual(gaps(...numbered(namespace, [4, 19], [4, 20], [4, 21], [5, 20], [5, 21], [5, 24])), [[24, 2]]);
});

// The numbers as listed from top to bottom, with the gaps as text.
const shown = (...stored) => {
  const { shots, missing } = listShots(stored.toSorted((a, b) => (b.time ?? -1) - (a.time ?? -1) || b.boot - a.boot || b.seq - a.seq));
  return shots.flatMap(({ key, seq }) => missing.has(key) ? [seq, `${missing.get(key)} missing`] : [seq]);
};
const timed = (times, ...shots) => numbered(namespace, ...shots).map((shot, i) => ({ ...shot, time: times[i] }));

test('shots without a time are listed by their number, with the gap where it belongs', () => {
  assert.deepEqual(shown(...timed([null, null, null], [1, 1], [2, 2], [2, 5])), [5, '2 missing', 2, 1]);
  assert.deepEqual(shown(...timed([10, 20, null, null, 50], [1, 1], [1, 2], [2, 5], [2, 6], [3, 7])), [7, 6, 5, '2 missing', 2, 1]);
  assert.deepEqual(shown(...timed([null, null, 30, 40], [1, 1], [1, 2], [2, 6], [2, 7])), [7, 6, '3 missing', 2, 1]);
  // Another history keeps its place.
  const older = numbered(nextNamespace, [9, 90]).map((shot) => ({ ...shot, time: 5 }));
  assert.deepEqual(shown(...older, ...timed([10, null], [1, 1], [2, 2])), [2, 1, 90]);
});

test('a gap goes below all shots that came after it, also if two groups are listed in another order', () => {
  assert.deepEqual(shown(...timed([10, 32, 31, 40], [1, 1], [1, 5], [1, 6], [1, 7])), [7, 5, 6, '3 missing', 1]);
});

test('loading reads the curve only of shots the machine has not sent yet', async (t) => {
  const db = new DatabaseSync(':memory:');
  t.after(() => db.close());
  let rows = [];
  const plain = adapter(db);
  const store = await createShotHistory({
    ...plain, async getAllAsync(...query) { rows = await plain.getAllAsync(...query); return rows; },
  });
  const curve = [{ t: 5500, index: '0', grams: 1, pulses: 0 }];
  await store.merge('hardware-a', namespace, [{ ...summary, id: '1', curve }, { id: '2', curve }]);
  assert.equal((await store.load('hardware-a')).length, 2);
  assert.deepEqual(rows.map(({ key, data }) => [key, 'curve' in JSON.parse(data)]), [[keyFor('1'), false], [keyFor('2'), true]]);
});
