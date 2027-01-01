import { mkdtempSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { DatabaseSync } from 'node:sqlite';
import { expect, onTestFinished, test } from 'vitest';
import { MachineCommandRejected, type MachineRequest } from '@/lib/machine-commands';
import { applyShotChanges, createShotHistory, type IdentifiedShot, listShots, type ShotCapture, type StoredShot } from '@/lib/shot-history';
import { readLiveSamples, readShotSummaries } from '@/lib/shot-protocol';
import { shotSync } from '@/lib/shot-sync';
import type { DeletedShot, FinishedShot, Sample, Shot } from '@/lib/shots';
import { assert } from '@/test/assert';

type Database = Parameters<typeof createShotHistory>[0];
type Transaction = Parameters<Parameters<Database['withExclusiveTransactionAsync']>[0]>[0];

// The store binds nothing but text.
const texts = (params: unknown[]) => params.map((param) => {
  assert.ok(typeof param === 'string');
  return param;
});

// Run the store's SQL on SQLite without loading Expo's native runtime in Node.
function adapter(db: DatabaseSync): Database {
  const transaction: Partial<Transaction> = {
    async getFirstAsync<T>(sql: string, ...params: unknown[]) { return (db.prepare(sql).get(...texts(params)) ?? null) as T | null; },
    async runAsync(sql: string, ...params: unknown[]) {
      const { changes, lastInsertRowid } = db.prepare(sql).run(...texts(params));
      return { changes: Number(changes), lastInsertRowId: Number(lastInsertRowid) };
    },
  };
  return {
    async execAsync(sql) { db.exec(sql); },
    async getAllAsync<T>(sql: string, ...params: unknown[]) { return db.prepare(sql).all(...texts(params)) as T[]; },
    async withExclusiveTransactionAsync(task) {
      db.exec('BEGIN IMMEDIATE');
      try {
        await task(transaction as Transaction);
        db.exec('COMMIT');
      } catch (error) {
        db.exec('ROLLBACK');
        throw error;
      }
    },
  };
}

const summary: IdentifiedShot = {
  id: '9007199254740993', boot: 4, seq: 19, uptime: 135, time: null, group: 1, button: 0,
  outcome: 0, byWeight: true, programming: false, duration: 257, pulses: 134,
  targetPulses: 0, targetWeight: 360, weight: 364, correction: 7,
};
const namespace = 0xFEDCBA9876543210n;
const nextNamespace = namespace + 1n;
const keyFor = (id: bigint | string, ns = namespace) => `${ns}:${id}`;
const storeKey = (shot: IdentifiedShot) => ({ ...shot, key: keyFor(shot.id) });
const listed = (shots: readonly StoredShot[]) => shots.filter((shot): shot is Shot => !('deleted' in shot));
const deleted = (id: bigint | string, seq: number | null, group = 1): DeletedShot =>
  ({ key: keyFor(id), deleted: true, boot: seq === null ? null : 4, group: seq === null ? 0 : group, seq });
// A row that must be there and not deleted.
function shotIn(row?: StoredShot) {
  assert.ok(row && !('deleted' in row));
  return row;
}

test('overlapping history merges by opaque ID and never drops older rows or another machine’s shots', async () => {
  const db = new DatabaseSync(':memory:');
  onTestFinished(() => db.close());
  const history = await createShotHistory(adapter(db));
  // Distinct IDs that share all legacy matching fields and cannot round-trip as JS numbers.
  const older = { ...summary, id: '9007199254740992', time: 10 };
  const otherMachine = { ...summary, weight: 221 };
  await history.merge('hardware-a', namespace, [older, summary]);
  await history.merge('hardware-b', namespace, [otherMachine]);
  await history.merge('hardware-a', namespace, [{ ...summary, time: 20 }]);
  assert.deepStrictEqual(await history.load('hardware-a'), [storeKey({ ...summary, time: 20 }), storeKey(older)]);
  assert.deepStrictEqual(await history.load('hardware-b'), [storeKey(otherMachine)]);
});

test('a capture survives both merge orders, overlapping samples and a database reopen', async () => {
  const dir = mkdtempSync(join(tmpdir(), 'brewpilot-history-'));
  const path = join(dir, 'shots.db');
  let db = new DatabaseSync(path);
  onTestFinished(() => {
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
  const orders: [string, IdentifiedShot, IdentifiedShot][] = [
    ['summary-first', summary, capture], ['capture-first', capture, summary],
  ];
  for (const [machine, first, second] of orders) {
    await Promise.all([history.merge(machine, namespace, [first]), history.merge(machine, namespace, [second])]);
    await history.merge(machine, namespace, [{ ...capture, curve: [overlap, end] }]);
    assert.deepStrictEqual(await history.load(machine), [storeKey({ ...summary, time: 100 })]);
    assert.deepStrictEqual(await history.curve(machine, keyFor(summary.id)), [start, overlap, end]);
  }
  await history.merge('pending', namespace, [{ id: summary.id, curve: [start, overlap, end] }]);
  assert.deepStrictEqual(await history.load('pending'), []);
  db.close();

  db = new DatabaseSync(path);
  const restored = await createShotHistory(adapter(db));
  for (const machine of ['summary-first', 'capture-first']) {
    await restored.merge(machine, namespace, [{ ...summary, curve: [] }]);
    assert.deepStrictEqual(await restored.load(machine), [storeKey({ ...summary, time: 100 })]);
    assert.deepStrictEqual(await restored.curve(machine, keyFor(summary.id)), [start, overlap, end]);
  }
  await restored.merge('pending', namespace, [summary]);
  assert.deepStrictEqual(await restored.load('pending'), [storeKey(summary)]);
  assert.deepStrictEqual(await restored.curve('pending', keyFor(summary.id)), [start, overlap, end]);
});

test('opening an existing name-keyed database keeps its curves without assigning them to a hardware ID', async () => {
  const db = new DatabaseSync(':memory:');
  onTestFinished(() => db.close());
  db.exec(`CREATE TABLE shots (
    machine TEXT NOT NULL, key TEXT NOT NULL, data TEXT NOT NULL, PRIMARY KEY (machine, key)
  )`);
  const legacy = JSON.stringify({ ...summary, key: '4-19', curve: [{ t: 700, grams: 1.3, pulses: 4 }] });
  db.prepare('INSERT INTO shots VALUES (?, ?, ?)').run('same-name', '4-19', legacy);
  const history = await createShotHistory(adapter(db));
  assert.deepStrictEqual(await history.load('same-name'), []);
  const unnamespaced = { ...summary, weight: 199 };
  db.prepare('INSERT INTO shot_history VALUES (?, ?, ?)').run('same-name', summary.id, JSON.stringify(unnamespaced));
  await history.merge('same-name', namespace, [summary]);
  const rows = new Map((await history.load('same-name')).map((row) => [row.key, row]));
  assert.deepStrictEqual(rows.get(summary.id), { ...unnamespaced, key: summary.id });
  assert.deepStrictEqual(rows.get(keyFor(summary.id)), storeKey(summary));
  assert.strictEqual(db.prepare('SELECT data FROM shots WHERE machine = ?').get('same-name')?.data, legacy);
});

function summaries(next: number, ids: bigint[] = [], fault = 0, ns = namespace) {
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

function livePage(id: bigint, active: boolean, first: bigint, end: bigint, times: number[], ns = namespace) {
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

test('resume live pages through handover and rediscover only the group whose shot changed', async () => {
  const db = new DatabaseSync(':memory:');
  onTestFinished(() => db.close());
  const store = await createShotHistory(adapter(db));
  let visible = await store.load('hardware-a');
  let updates = 0;
  onTestFinished(store.subscribe((id, changes) => {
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
  const observed: [number, bigint, bigint][] = [];
  const exchange = (...pages: (Error | Uint8Array)[]): MachineRequest => async (op, payload) => {
    assert.strictEqual(op, 6);
    const view = new DataView(payload.buffer);
    observed.push([payload[0], view.getBigUint64(1, true), view.getBigUint64(9, true)]);
    const page = pages.shift();
    assert.isDefined(page);
    if (page instanceof Error) throw page;
    return page;
  };
  const ble = exchange(livePage(a, true, first, first + 4n, [5400, 5650]), livePage(b, true, 0n, 1n, [0]));
  assert.strictEqual((await sync.livePage(ble, 1, signal)).more, true);
  await sync.livePage(ble, 2, signal);
  const partial = await store.load('hardware-a');
  assert.deepStrictEqual(visible, partial);
  assert.strictEqual(updates, 1); // No visible row for the sub-five-second group 2 capture.
  assert.deepStrictEqual(partial.map((row) => shotIn(row)).map(({ key, incomplete }) => [key, incomplete]), [[keyFor(a), true]]);

  const disconnected = new Error('Link lost');
  await expect(sync.livePage(exchange(disconnected), 2, signal)).rejects.toThrow(disconnected);
  const wifi = exchange(
    livePage(a, false, first + 2n, first + 4n, [5900, 6150]),
    new MachineCommandRejected(4), livePage(c, true, 0n, 1n, [0]),
    livePage(b, true, 1n, 2n, [250]),
  );
  assert.strictEqual((await sync.livePage(wifi, 1, signal)).refresh, true);
  await sync.livePage(wifi, 1, signal);
  await sync.livePage(wifi, 2, signal);
  assert.deepStrictEqual(observed, [
    [1, 0n, 0n], [2, 0n, 0n], [2, b, 1n], [1, a, first + 2n], [1, a, first + 4n], [1, 0n, 0n], [2, b, 1n],
  ]);
  assert.strictEqual(sync.windows.get(1)?.id, c);
  const slots: number[] = [];
  const history: MachineRequest = async (op, payload) => {
    assert.strictEqual(op, 5);
    slots.push(payload[0]);
    return payload[0] === 0 ? summaries(6, [a, b, d], 1) : summaries(20);
  };
  assert.deepStrictEqual(await sync.history(history, signal), { fault: true });
  const shots = await store.load('hardware-a');
  assert.deepStrictEqual(visible, shots);
  assert.strictEqual(shotIn(shots[0]).time, 1_765_700_000_000);
  assert.deepStrictEqual(await store.curve('hardware-a', keyFor(a)), [
    { index: '9007199254740993', t: 5400, pulses: 1080, grams: -1.3 },
    { index: '9007199254740994', t: 5650, pulses: 1130, grams: null },
    { index: '9007199254740995', t: 5900, pulses: 1180, grams: -1.3 },
    { index: '9007199254740996', t: 6150, pulses: 1230, grams: null },
  ]);
  assert.deepStrictEqual(await store.curve('hardware-a', keyFor(b)), [
    { index: '0', t: 0, pulses: 0, grams: -1.3 }, { index: '1', t: 250, pulses: 50, grams: -1.3 },
  ]);
  assert.strictEqual(await store.curve('hardware-a', keyFor(d)), undefined);
  assert.ok(shots.every((shot) => !('curve' in shot)));
  const beforeRepeat = visible;
  assert.deepStrictEqual(await sync.history(history, signal), { fault: true });
  assert.strictEqual(visible, beforeRepeat); // Identical summaries publish nothing.
  assert.deepStrictEqual(slots, [0, 6, 0, 6]);
  await sync.livePage(exchange(livePage(c, false, 1n, 2n, [2750])), 1, signal);
  await store.remove('hardware-a', keyFor(a));
  assert.deepStrictEqual(await sync.history(history, signal), { fault: true });
  assert.deepStrictEqual(visible, await store.load('hardware-a'));
  assert.deepStrictEqual(listed(visible).map(({ key }) => key), [keyFor(d), keyFor(b)]);
  assert.deepStrictEqual(visible.filter((shot) => 'deleted' in shot), [deleted(a, 19)]);
});

test('a running shot keeps its start after the machine has overwritten it', async () => {
  const db = new DatabaseSync(':memory:');
  onTestFinished(() => db.close());
  const sync = shotSync('hardware-a', await createShotHistory(adapter(db)));
  const times = Array.from({ length: 180 }, (_, i) => i * 250); // 45 s; the machine keeps 32 s.
  for (let first = 0; first < times.length; first += 12) {
    const page = livePage(7n, true, BigInt(first), BigInt(first + 12), times.slice(first, first + 12));
    await sync.livePage(async () => page, 1, new AbortController().signal);
  }
  assert.deepStrictEqual(sync.windows.get(1)?.curve.map((sample) => sample.t), times);
});

test('a weighed curve continues to the settled weight and stays until the next shot has finished', async () => {
  const db = new DatabaseSync(':memory:');
  onTestFinished(() => db.close());
  const store = await createShotHistory(adapter(db));
  const sync = shotSync('hardware-a', store);
  const { signal } = new AbortController();
  const poll = (id: bigint, active: boolean, first: number, times: number[]) =>
    sync.livePage(async () => livePage(id, active, BigInt(first), BigInt(first + times.length), times), 1, signal, 1);
  const settle = (t: number, grams: number | null, phase = 'settling') => {
    const start = sync.windows.get(1)?.start;
    assert.isDefined(start);
    sync.settle([{ phase, grams }, { phase: 'idle', grams: null }], start + t);
  };

  await poll(7n, true, 0, [0, 5500]);
  settle(5600, 30, 'running');
  settle(5700, 34.5); // The app can see the scale settle before it reads the closing sample.
  assert.deepStrictEqual(sync.finished(), []);
  await poll(7n, false, 2, [5750]);
  settle(6000, 35.2);
  settle(6500, 36.4);
  settle(6600, null);
  settle(9000, 0, 'idle'); // The cup is gone.
  const [shot] = sync.finished();
  assert.deepStrictEqual([shot.group, shot.button, shot.seconds], [1, 1, 5.75]);
  assert.deepStrictEqual(shot.curve.slice(3), [
    { t: 6000, grams: 35.2, pulses: 1150, index: '3', settling: true },
    { t: 6500, grams: 36.4, pulses: 1150, index: '4', settling: true },
  ]);

  await poll(7n, false, 3, []);
  settle(7000, 36.5);
  await poll(7n, false, 3, []);
  await poll(7n, false, 3, []);
  const [saved] = await store.load('hardware-a');
  assert.strictEqual(saved.key, shot.key);
  assert.strictEqual(saved.group, shot.group);
  const curve = await store.curve('hardware-a', saved.key);
  assert.deepStrictEqual(curve, sync.finished()[0].curve);
  assert.deepStrictEqual(curve?.map(({ index }) => index), ['0', '1', '2', '3', '4', '5']);
  assert.strictEqual(shotIn(saved).duration, 57); // The settling time is not part of the pour.

  // The machine rejects the old shot's cursor once the next one runs.
  const begin = (id: bigint, times: number[]) => {
    const next = [new MachineCommandRejected(4), livePage(id, true, 0n, BigInt(times.length), times)];
    return sync.livePage(async () => {
      const page = next.shift();
      assert.isDefined(page);
      if (page instanceof Error) throw page;
      return page;
    }, 1, signal, 1);
  };
  await begin(8n, [0]);
  assert.isDefined(curve);
  const kept: FinishedShot[] = [{ ...shot, curve, ranAgain: true }];
  assert.deepStrictEqual(sync.finished(), kept);
  await poll(8n, false, 1, [1200]);
  assert.deepStrictEqual(sync.finished(), kept); // A flush does not replace the shot.
  await begin(9n, [0, 6000]);
  assert.deepStrictEqual(sync.finished(), kept);
  await poll(9n, false, 2, [6250]);
  assert.deepStrictEqual(sync.finished().map(({ key, ranAgain }) => [key, ranAgain]), [[keyFor(9n), undefined]]);
});

test('the last shot goes once the machine lists a newer one that the app missed', async () => {
  const db = new DatabaseSync(':memory:');
  onTestFinished(() => db.close());
  const sync = shotSync('hardware-a', await createShotHistory(adapter(db)));
  const { signal } = new AbortController();
  const watch = async (id: bigint, group: number) => {
    await sync.livePage(async () => livePage(id, true, 0n, 2n, [0, 5500]), group, signal);
    await sync.livePage(async () => livePage(id, false, 2n, 3n, [5750]), group, signal);
  };
  const history = (...ids: bigint[]) => sync.history(async () => summaries(20, ids), signal);
  const keys = () => sync.finished().map(({ key }) => key);

  await watch(7n, 2);
  assert.deepStrictEqual(keys(), [keyFor(7n)]);
  await watch(8n, 1);
  assert.deepStrictEqual(keys(), [keyFor(8n), keyFor(7n)]); // By group, not by time.
  await history(8n, 7n);
  assert.deepStrictEqual(keys(), [keyFor(8n), keyFor(7n)]);

  // Group 1 ran shot 9 while the app was disconnected.
  const missed = [new MachineCommandRejected(4), livePage(9n, false, 0n, 2n, [0, 6000])];
  await sync.livePage(async () => {
    const page = missed.shift();
    assert.isDefined(page);
    if (page instanceof Error) throw page;
    return page;
  }, 1, signal);
  await history(9n, 7n);
  assert.deepStrictEqual(keys(), [keyFor(7n)]);

  // Group 2 ran shot 10, but its live samples can't be read yet.
  await history(9n, 10n);
  assert.deepStrictEqual(keys(), []);
});

test('reject malformed history pages and live cursors', async () => {
  const { signal } = new AbortController();
  await expect(readShotSummaries(async () => summaries(0), signal)).rejects.toThrow(/history page/);
  await expect(readShotSummaries(async () => summaries(20, [0n]), signal)).rejects.toThrow(/summary identity/);
  await expect(readShotSummaries(async () => summaries(20, [], 0, 0n), signal)).rejects.toThrow(/namespace/);
  await expect(readShotSummaries(async () => summaries(20, [1n, 2n, 3n, 4n, 5n, 6n]), signal)).rejects.toThrow(/history page/);
  await expect(readLiveSamples(async () => livePage(2n, true, 1n, 2n, [0]), 1, 1n, 1n)).rejects.toThrow(/live shot cursor/);
  await expect(readLiveSamples(async () => livePage(2n, true, 1n, 2n, []), 1, 2n, 1n)).rejects.toThrow(/live shot cursor/);
});

test('uptime estimates use an anchor from the same boot only', async () => {
  const db = new DatabaseSync(':memory:');
  onTestFinished(() => db.close());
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
  assert.deepStrictEqual(rows.map((row) => shotIn(row)).map(({ time, estimatedTime }) => [time, estimatedTime]), [
    [1_765_700_000_000, undefined], [1_765_699_940_000, true], [null, undefined],
  ]);
});

test('erase with reused IDs restarts every cursor and isolates prior curves and tombstones', async () => {
  const db = new DatabaseSync(':memory:');
  onTestFinished(() => db.close());
  const store = await createShotHistory(adapter(db));
  let visible = await store.load('hardware-a');
  onTestFinished(store.subscribe((id, changes) => {
    if (id === 'hardware-a') visible = applyShotChanges(visible, changes);
  }));
  const sync = shotSync('hardware-a', store);
  const { signal } = new AbortController();
  const a = BigInt(summary.id);
  const b = a + 1n;
  const live = (ns: bigint, id: bigint, times: number[]): MachineRequest => async (op, payload) => {
    assert.strictEqual(op, 6);
    const cursor = new DataView(payload.buffer);
    const first = cursor.getBigUint64(9, true);
    if (first) assert.strictEqual(cursor.getBigUint64(1, true), id);
    return livePage(id, true, first, BigInt(times.length), times.slice(Number(first)), ns);
  };
  await sync.livePage(live(namespace, a, [0, 5250]), 1, signal);
  await sync.livePage(live(namespace, b, [0, 5400]), 2, signal);
  assert.deepStrictEqual(visible, await store.load('hardware-a'));
  assert.deepStrictEqual(visible.map((row) => shotIn(row).group).toSorted(), [1, 2]);
  await sync.history(async () => summaries(20, [a, b]), signal);
  await store.remove('hardware-a', keyFor(b));

  const indices: bigint[] = [];
  const replacement = live(nextNamespace, a, [0, 5500, 6000]);
  assert.strictEqual((await sync.livePage(async (op, payload) => {
    indices.push(new DataView(payload.buffer).getBigUint64(9, true));
    return replacement(op, payload);
  }, 1, signal)).refresh, true);
  assert.deepStrictEqual(indices, [2n, 0n]);
  await sync.livePage(async (op, payload) => {
    assert.strictEqual(new DataView(payload.buffer).getBigUint64(1, true), 0n);
    return live(nextNamespace, b, [0, 5600])(op, payload);
  }, 2, signal);

  await expect(sync.history(async (_, payload) => payload[0] === 0
    ? summaries(5, [a], 0, nextNamespace)
    : summaries(20, [b], 0, namespace), signal)).rejects.toThrow(/namespace changed/);
  let rows = new Map((await store.load('hardware-a')).map((row) => [row.key, row]));
  assert.strictEqual(shotIn(rows.get(keyFor(a, nextNamespace))).incomplete, true);
  await sync.history(async () => summaries(20, [a, b], 0, nextNamespace), signal);
  assert.deepStrictEqual(visible, await store.load('hardware-a'));
  rows = new Map(visible.map((row) => [row.key, row]));
  assert.strictEqual(listed(visible).length, 3);
  assert.deepStrictEqual((await store.curve('hardware-a', keyFor(a)))?.map(({ t }) => t), [0, 5250]);
  assert.deepStrictEqual((await store.curve('hardware-a', keyFor(a, nextNamespace)))?.map(({ t }) => t), [0, 5500, 6000]);
  assert.strictEqual(shotIn(rows.get(keyFor(b, nextNamespace))).outcome, 0);
  assert.deepStrictEqual(rows.get(keyFor(b)), deleted(b, 20, 2));
});

test('committed deltas from concurrent groups, a late summary and deletion agree with a full load', async () => {
  const db = new DatabaseSync(':memory:');
  onTestFinished(() => db.close());
  const store = await createShotHistory(adapter(db));
  const machine = 'hardware-a';
  const a: ShotCapture = { id: '19', group: 1, start: 10_000, curve: [{ t: 5500, pulses: 83, grams: null }] };
  const b: ShotCapture = { id: '2', group: 2, start: 8000, curve: [{ t: 6500, pulses: 101, grams: 12.7 }] };
  await store.merge(machine, namespace, [a]);
  let visible = await store.load(machine);
  onTestFinished(store.subscribe((owner, changes) => {
    if (owner === machine) visible = applyShotChanges(visible, changes);
  }));
  const finalA = { ...summary, id: a.id, time: 100, group: 1 };
  await Promise.all([
    store.merge(machine, namespace, [b]),
    store.merge(machine, namespace, [finalA]),
    store.merge('hardware-b', namespace, [{ ...summary, id: a.id, time: 99_999 }]),
  ]);
  assert.deepStrictEqual(visible, await store.load(machine));
  assert.deepStrictEqual(visible.map((row) => shotIn(row)).map(({ key, time }) => [key, time]), [[keyFor(b.id), 14_500], [keyFor(a.id), 100]]);
  await Promise.all([
    store.discardCapture(machine, namespace, a.id), // A late capture cleanup cannot erase a summary.
    store.remove(machine, keyFor(b.id)),
    store.merge(machine, namespace, [{ ...summary, id: b.id, group: 2, time: 20_000 }]),
  ]);
  assert.deepStrictEqual(visible, await store.load(machine));
  assert.deepStrictEqual(listed(visible).map(({ key }) => key), [keyFor(a.id)]);
  await store.merge(machine, nextNamespace, [b]);
  await store.discardCapture(machine, nextNamespace, b.id);
  assert.deepStrictEqual(visible, await store.load(machine));
  assert.deepStrictEqual(listed(visible).map(({ key }) => key), [keyFor(a.id)]);
});

test('a reopened capture merges a retained suffix, uses its observed time and can be deleted before settlement', async () => {
  const dir = mkdtempSync(join(tmpdir(), 'brewpilot-orphan-'));
  const path = join(dir, 'shots.db');
  let db = new DatabaseSync(path);
  onTestFinished(() => { if (db.isOpen) db.close(); rmSync(dir, { recursive: true, force: true }); });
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
  const capture = shotIn(rows.find(({ key }) => key === keyFor(a)));
  assert.strictEqual(capture.incomplete, true);
  assert.strictEqual(capture.time, start + 7400);
  assert.deepStrictEqual((await store.curve('hardware-a', keyFor(a)))?.map(({ index }) => index), ['8', '19', '20']);
  await store.remove('hardware-a', keyFor(b));

  const page = summaries(20, [a, b]);
  const view = new DataView(page.buffer);
  view.setUint32(14, 0, true); // First record has no SNTP clock.
  view.setUint16(28, 74, true);
  await sync.history(async () => page, signal);
  rows = await store.load('hardware-a');
  assert.deepStrictEqual(rows[1], deleted(b, 20, 2)); // It was deleted before the machine had numbered it.
  assert.strictEqual(rows.length, 2);
  assert.strictEqual(shotIn(rows[0]).time, start + 7400);
  assert.strictEqual(shotIn(rows[0]).estimatedTime, true);
  assert.strictEqual(shotIn(rows[0]).incomplete, undefined);
  view.setUint32(14, 1_765_701_234, true);
  await sync.history(async () => page, signal);
  view.setUint32(14, 0, true);
  await sync.history(async () => page, signal);
  assert.strictEqual(shotIn((await store.load('hardware-a'))[0]).time, 1_765_701_234_000);
});

test('an aborted in-flight selection cannot write to either machine', async () => {
  const db = new DatabaseSync(':memory:');
  onTestFinished(() => db.close());
  const store = await createShotHistory(adapter(db));
  const first = shotSync('hardware-a', store);
  const replacement = shotSync('hardware-b', store);
  const abort = new AbortController();
  const reply = Promise.withResolvers<Uint8Array>();
  const pending = first.history(() => reply.promise, abort.signal);
  abort.abort();
  await replacement.history(async () => summaries(20, [1n]), new AbortController().signal);
  reply.resolve(summaries(20, [2n]));
  await expect(pending).rejects.toMatchObject({ name: 'AbortError' });
  assert.deepStrictEqual(await store.load('hardware-a'), []);
  assert.deepStrictEqual((await store.load('hardware-b')).map(({ key }) => key), [keyFor(1n)]);
});

test('a curve that is missing, unreadable or deleted is none, and unreadable shots do not block the list or a sync', async () => {
  const db = new DatabaseSync(':memory:');
  onTestFinished(() => db.close());
  const store = await createShotHistory(adapter(db));
  const curve = [{ t: 0, index: '0', grams: 1, pulses: 0 }];
  const save = (id: string, data: string) => db.prepare('INSERT INTO shot_history VALUES (?, ?, ?)').run('hardware-a', keyFor(id), data);
  save('1', '{"outcome":0,"curve":[{');
  save('2', JSON.stringify({ ...summary, id: '2', curve: 'x' }));
  save('3', JSON.stringify({ id: '3', curve: null }));
  save('4', JSON.stringify({ ...summary, id: '4' }));
  save('6', '{"id":"6"}');
  save('7', '5');
  assert.deepStrictEqual((await store.load('hardware-a')).map(({ key }) => key), [keyFor('2'), keyFor('4')]);
  for (const id of ['1', '2', '3', '4', '5', '6', '7']) assert.strictEqual(await store.curve('hardware-a', keyFor(id)), undefined);
  for (const id of ['6', '7']) await store.merge('hardware-a', namespace, [{ id, curve }]);
  assert.deepStrictEqual(await store.curve('hardware-a', keyFor('6')), curve);
  // A flush is dropped whatever its row holds, a shot with a summary never.
  save('8', '{"curve":[{');
  save('9', '{}');
  for (const id of ['4', '6', '7', '8', '9']) await store.discardCapture('hardware-a', namespace, id);
  assert.deepStrictEqual(db.prepare('SELECT shot_id FROM shot_history ORDER BY shot_id').all().map((row) => row.shot_id),
    ['1', '2', '3', '4'].map((id) => keyFor(id)));
  await store.merge('hardware-a', namespace, ['1', '2', '3'].map((id) => ({ ...summary, id, curve })));
  for (const id of ['1', '2', '3']) assert.deepStrictEqual(await store.curve('hardware-a', keyFor(id)), curve);
  await store.remove('hardware-a', keyFor('2'));
  assert.strictEqual(await store.curve('hardware-a', keyFor('2')), undefined);
  // A curve that arrives late neither brings the shot back nor drops its number.
  await store.merge('hardware-a', namespace, [{ id: '2', curve }]);
  await store.discardCapture('hardware-a', namespace, '2');
  assert.deepStrictEqual((await store.load('hardware-a')).filter((shot) => 'deleted' in shot), [deleted('2', 19)]);
});

const sample = (i: number): Sample => ({ t: 5000 + i * 250, index: String(i), grams: i, pulses: i });

test('an open shot is a new object whenever its curve grows, and only then', async () => {
  const db = new DatabaseSync(':memory:');
  onTestFinished(() => db.close());
  const store = await createShotHistory(adapter(db));
  await store.merge('hardware-a', namespace, [{ id: '1', curve: [sample(0)] }, { ...summary, id: '2', curve: [sample(0)] }]);
  let visible = await store.load('hardware-a');
  onTestFinished(store.subscribe((_, changes) => { visible = applyShotChanges(visible, changes); }));
  const find = (id: string) => visible.find(({ key }) => key === keyFor(id));
  for (const id of ['1', '2']) {
    const open = find(id);
    const other = find(id === '1' ? '2' : '1');
    await store.merge('hardware-a', namespace, [{ id, curve: [sample(1)] }]);
    assert.notStrictEqual(find(id), open);
    assert.strictEqual(find(id === '1' ? '2' : '1'), other);
    assert.strictEqual((await store.curve('hardware-a', keyFor(id)))?.length, 2);
  }
});

// Lists shots as [boot, number, what]: 'deleted', 'watched' without a number, or nothing for a normal one.
type Numbered = [boot: number, seq: number, what?: 'deleted' | 'watched'];
const numbered = (ns: bigint, ...shots: Numbered[]) => shots.map(([boot, seq, what], i): StoredShot => ({
  ...summary, key: keyFor((BigInt(boot) << 32n) + BigInt(i + 1), ns), boot, seq: what === 'watched' ? null : seq,
  ...(what === 'deleted' ? { deleted: true } : { time: i }),
}));
const gaps = (...shots: StoredShot[]) => {
  const { missing } = listShots(shots.toReversed());
  return shots.flatMap(({ key, seq }) => missing.has(key) ? [[seq, missing.get(key)]] : []);
};

test('a jump in the numbers is a gap before the newer shot, shots before the first one are not', () => {
  assert.deepStrictEqual(gaps(), []);
  assert.deepStrictEqual(gaps(...numbered(namespace, [4, 7])), []);
  assert.deepStrictEqual(gaps(...numbered(namespace, [4, 7], [4, 8], [5, 21], [5, 22], [5, 24])), [[21, 12], [24, 1]]);
});

test('two groups can finish in another order than they started', () => {
  assert.deepStrictEqual(gaps(...numbered(namespace, [4, 7], [4, 9], [4, 8], [4, 10])), []);
});

test('deleted shots are not missing, and a gap needs a listed shot on both sides', () => {
  assert.deepStrictEqual(gaps(...numbered(namespace, [4, 7], [4, 8, 'deleted'], [4, 9])), []);
  assert.deepStrictEqual(gaps(...numbered(namespace, [4, 7], [4, 10, 'deleted'], [4, 14])), [[14, 5]]);
  assert.deepStrictEqual(gaps(...numbered(namespace, [4, 7], [4, 8], [4, 12, 'deleted'])), []);
  assert.deepStrictEqual(gaps(...numbered(namespace, [4, 2, 'deleted'], [4, 7], [4, 8])), []);
});

test('a shot the app watched without getting its number is not missing', () => {
  assert.deepStrictEqual(gaps(...numbered(namespace, [4, 7], [4, 0, 'watched'], [5, 9])), []);
  assert.deepStrictEqual(gaps(...numbered(namespace, [4, 7], [4, 0, 'watched'], [5, 11], [5, 0, 'watched'])), [[11, 2]]);
});

test('a watched shot on another group cannot fill a gap entirely before or after its boot', () => {
  const [first, third] = numbered(namespace, [5, 21], [5, 23]);
  for (const boot of [4, 6]) {
    const [capture] = numbered(namespace, [boot, 0, 'watched']);
    const watched = { ...capture, boot: null, group: 2 };
    assert.deepStrictEqual(gaps(first, third, watched), [[23, 1]]);
    assert.deepStrictEqual(gaps(first, third, { ...watched, deleted: true }), [[23, 1]]);
  }
});

// Shots in the order they finished: ID, number (null if only watched) and group.
const finishedAs = (...shots: [id: number, seq: number | null, group: number, what?: 'deleted'][]) => shots.map(([id, seq, group, what]): StoredShot => (
  what ? { key: keyFor(BigInt(id)), deleted: true, boot: 4, group, seq } : { ...summary, key: keyFor(BigInt(id)), seq, group, time: id }
));

test('a watched shot fills the gap where it finished, also if shots of the other group started in between', () => {
  // A long shot ended after a later one.
  assert.deepStrictEqual(gaps(...finishedAs([2, 1, 2], [1, null, 1], [3, 3, 2])), []);
  assert.deepStrictEqual(gaps(...finishedAs([2, 1, 2, 'deleted'], [4, 2, 2], [1, null, 1], [5, 4, 1])), []);
  // A short one ended before an earlier one.
  assert.deepStrictEqual(gaps(...finishedAs([1, 1, 1], [3, null, 2], [2, 3, 1])), []);
  // It fills only one gap, and never one it cannot have been in.
  assert.deepStrictEqual(gaps(...finishedAs([2, 1, 2], [1, null, 1], [3, 3, 2], [4, 5, 2])), [[5, 1]]);
  assert.deepStrictEqual(gaps(...finishedAs([1, null, 1], [2, 1, 1], [3, 3, 1])), [[3, 1]]);
  assert.deepStrictEqual(gaps(...finishedAs([1, 1, 1], [2, 3, 1], [3, null, 1])), [[3, 1]]);
  // A gap below the first listed shot does not use it up.
  assert.deepStrictEqual(gaps(...finishedAs([2, 1, 2, 'deleted'], [4, 3, 2], [1, null, 1], [5, 5, 2])), []);
  // The first watched shot fits both gaps, the other one only the first.
  assert.deepStrictEqual(gaps(...finishedAs([2, 1, 2], [1, null, 1], [3, null, 2], [4, 3, 2], [5, 5, 2])), []);
});

test.each([1, undefined])('a deleted unnumbered shot keeps its group %s through reload and a late summary', async (group) => {
  const db = new DatabaseSync(':memory:');
  onTestFinished(() => db.close());
  let store = await createShotHistory(adapter(db));
  const capture: ShotCapture = { id: '1', group, curve: [{ t: 5500, grams: 8, pulses: 30 }] };
  const first = { ...summary, id: '2', group: 2, seq: 1 };
  const third = { ...summary, id: '3', group: 2, seq: 3 };
  await store.merge('hardware-a', namespace, [capture, first, third]);
  await store.merge('hardware-a', namespace, [{ id: capture.id, curve: [{ t: 6000, grams: 9, pulses: 30, settling: true }] }]);
  await store.remove('hardware-a', keyFor(capture.id));
  store = await createShotHistory(adapter(db));
  let rows = await store.load('hardware-a');
  assert.deepStrictEqual(rows.find(({ key }) => key === keyFor(capture.id)), {
    key: keyFor(capture.id), deleted: true, boot: null, group: group ?? 0, seq: null,
  });
  assert.deepStrictEqual([...listShots(rows).missing], []);
  assert.deepStrictEqual(listShots(rows).shots.map(({ seq }) => seq), [3, 1]);

  // A capture replay must neither revive the shot nor prevent a later summary from numbering it.
  await store.merge('hardware-a', namespace, [{ ...capture, group: undefined }]);
  rows = await store.load('hardware-a');
  assert.strictEqual(rows.find(({ key }) => key === keyFor(capture.id))?.group, group ?? 0);
  assert.deepStrictEqual([...listShots(rows).missing], []);
  await store.merge('hardware-a', namespace, [{ ...summary, id: capture.id, group: 1, seq: 2 }]);
  store = await createShotHistory(adapter(db));
  rows = await store.load('hardware-a');
  assert.deepStrictEqual(rows.find(({ key }) => key === keyFor(capture.id)), deleted(capture.id, 2));
  assert.deepStrictEqual([...listShots(rows).missing], []);
  assert.deepStrictEqual(listShots(rows).shots.map(({ seq }) => seq), [3, 1]);
  assert.strictEqual(await store.curve('hardware-a', keyFor(capture.id)), undefined);
});

test('numbers that start again or repeat never make a gap', () => {
  const erased = numbered(nextNamespace, [1, 3], [1, 5]);
  assert.deepStrictEqual(gaps(...numbered(namespace, [4, 90], [4, 91]), ...erased), [[5, 1]]);
  // The machine lost power before it saved 20 and 21, and used the numbers again.
  assert.deepStrictEqual(gaps(...numbered(namespace, [4, 19], [4, 20], [4, 21], [5, 20], [5, 21], [5, 24])), [[24, 2]]);
});

// The numbers as listed from top to bottom, with the gaps as text.
const shown = (...stored: Shot[]) => {
  const { shots, missing } = listShots(stored.toSorted((a, b) => (b.time ?? -1) - (a.time ?? -1) || (b.boot ?? 0) - (a.boot ?? 0) || (b.seq ?? 0) - (a.seq ?? 0)));
  return shots.flatMap(({ key, seq }) => missing.has(key) ? [seq, `${missing.get(key)} missing`] : [seq]);
};
const timed = (times: (number | null)[], ...shots: Numbered[]) =>
  numbered(namespace, ...shots).map((shot, i) => ({ ...shotIn(shot), time: times[i] }));

test('shots without a time are listed by their number, with the gap where it belongs', () => {
  assert.deepStrictEqual(shown(...timed([null, null, null], [1, 1], [2, 2], [2, 5])), [5, '2 missing', 2, 1]);
  assert.deepStrictEqual(shown(...timed([10, 20, null, null, 50], [1, 1], [1, 2], [2, 5], [2, 6], [3, 7])), [7, 6, 5, '2 missing', 2, 1]);
  assert.deepStrictEqual(shown(...timed([null, null, 30, 40], [1, 1], [1, 2], [2, 6], [2, 7])), [7, 6, '3 missing', 2, 1]);
  // Another history keeps its place.
  const older = numbered(nextNamespace, [9, 90]).map((shot) => ({ ...shotIn(shot), time: 5 }));
  assert.deepStrictEqual(shown(...older, ...timed([10, null], [1, 1], [2, 2])), [2, 1, 90]);
});

test('a gap goes below all shots that came after it, also if two groups are listed in another order', () => {
  assert.deepStrictEqual(shown(...timed([10, 32, 31, 40], [1, 1], [1, 5], [1, 6], [1, 7])), [7, 5, 6, '3 missing', 1]);
});

test('loading reads the curve only of shots the machine has not sent yet', async () => {
  const db = new DatabaseSync(':memory:');
  onTestFinished(() => db.close());
  type Row = { data: string; key: string };
  let rows: Row[] = [];
  const plain = adapter(db);
  const store = await createShotHistory({
    ...plain, async getAllAsync<T>(sql: string, ...params: unknown[]) {
      const found = await plain.getAllAsync<Row & T>(sql, ...texts(params));
      rows = found;
      return found;
    },
  });
  const curve = [{ t: 5500, index: '0', grams: 1, pulses: 0 }];
  await store.merge('hardware-a', namespace, [{ ...summary, id: '1', curve }, { id: '2', curve }]);
  assert.strictEqual((await store.load('hardware-a')).length, 2);
  assert.deepStrictEqual(rows.map(({ key, data }) => [key, 'curve' in (JSON.parse(data) as object)]), [[keyFor('1'), false], [keyFor('2'), true]]);
});
