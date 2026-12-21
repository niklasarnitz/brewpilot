import type { SQLiteDatabase } from 'expo-sqlite';
import type { Sample, Shot } from '@/lib/shots';

// The transport supplies an opaque firmware ID for both the capture and the summary.
export type IdentifiedShot = Omit<Shot, 'key'> & { id: string; start?: number };
export type ShotCapture = { id: string; curve: Sample[]; group?: number; button?: number; start?: number };
type Entry = IdentifiedShot | ShotCapture;

// Keep the same table so unnamespaced rows remain readable without ever matching a new reply.
const storedId = (namespace: bigint, id: string) => `${namespace}:${id}`;

function mergeCurve(saved?: Sample[], incoming?: Sample[]) {
  if (!incoming?.length) return saved;
  if (!saved?.length) return incoming;

  const samples = new Map(saved.map((sample) => [sample.index ?? sample.t, sample]));
  for (const sample of incoming) {
    const key = sample.index ?? sample.t;
    const previous = samples.get(key);
    if (!previous || (previous.grams === null && sample.grams !== null)) {
      samples.set(key, sample);
    }
  }
  return [...samples.values()].sort((a, b) => {
    if (a.index === undefined || b.index === undefined) return a.t - b.t;
    return a.index.length - b.index.length || a.index.localeCompare(b.index);
  });
}

function mergeEntry(saved: Entry | undefined, incoming: Entry): Entry {
  const curve = mergeCurve(saved?.curve, incoming.curve);
  const start = saved?.start ?? incoming.start;
  if (!('outcome' in incoming)) {
    if (!saved || !('outcome' in saved)) return {
      ...incoming, button: saved?.button ?? incoming.button, start, curve: curve ?? incoming.curve,
    };
    const time = saved.time ?? (start === undefined ? null : start + saved.duration * 100);
    return { ...saved, start, time, estimatedTime: saved.estimatedTime || (saved.time === null && time !== null) || undefined, curve };
  }
  const previous = saved && 'outcome' in saved ? saved : undefined;
  const settled = previous?.outcome != null && incoming.outcome === null;
  const primary = settled ? previous : incoming;
  const fallback = settled ? incoming : previous;
  const exact = (primary.estimatedTime ? null : primary.time) ?? (fallback?.estimatedTime ? null : fallback?.time);
  const observed = start === undefined ? null : start + primary.duration * 100;
  const time = exact ?? observed ?? fallback?.time ?? primary.time;
  return { ...primary, start, time, estimatedTime: exact == null && time !== null || undefined, curve };
}

function captureRow(key: string, capture: ShotCapture): Shot | undefined {
  const last = capture.curve.at(-1);
  // An open or abandoned window proves only a lower bound on the pour's duration.
  if (!last || last.t < 5000) return;
  return {
    key, boot: null, seq: null, uptime: null, time: capture.start === undefined ? null : capture.start + last.t,
    estimatedTime: capture.start === undefined ? undefined : true, incomplete: true,
    group: capture.group ?? 0, button: capture.button ?? -1, outcome: null,
    duration: Math.floor(last.t / 100), pulses: last.pulses, weight: null,
    byWeight: false, programming: false, targetPulses: 0, targetWeight: 0, correction: 0,
    curve: capture.curve,
  };
}

export async function createShotHistory(database: Pick<
  SQLiteDatabase, 'execAsync' | 'getAllAsync' | 'withExclusiveTransactionAsync'
>) {
  // Legacy rows are keyed by display name. Leave them intact and unassigned: a name
  // can belong to several machines and a renamed machine may have several old names.
  await database.execAsync(`
    CREATE TABLE IF NOT EXISTS shot_history (
      machine_id TEXT NOT NULL,
      shot_id TEXT NOT NULL,
      data TEXT NOT NULL,
      PRIMARY KEY (machine_id, shot_id)
    );
  `);

  let writes: Promise<unknown> = Promise.resolve();
  function write<T>(job: () => Promise<T>) {
    const next = writes.then(job);
    writes = next.catch(() => undefined);
    return next;
  }

  return {
    async load(machineId: string) {
      const rows = await database.getAllAsync<{ key: string; data: string }>(
        'SELECT shot_id AS key, data FROM shot_history WHERE machine_id = ?', machineId,
      );
      return rows.flatMap(({ key, data }) => {
        const entry = JSON.parse(data) as Entry | null;
        if (!entry) return [];
        if ('outcome' in entry) return [{ ...entry, key }];
        const capture = captureRow(key, entry);
        return capture ? [capture] : [];
      }).sort(
        (a, b) => (b.time ?? -1) - (a.time ?? -1) || (b.boot ?? 0) - (a.boot ?? 0) ||
          (b.seq ?? 0) - (a.seq ?? 0),
      );
    },

    // Merge a delta, never replace the local history with the controller's bounded window.
    merge(machineId: string, namespace: bigint, incoming: readonly Entry[]) {
      if (!incoming.length) return Promise.resolve(false);
      return write(async () => {
        let changed = false;
        await database.withExclusiveTransactionAsync(async (tx) => {
          for (const shot of incoming) {
            const key = storedId(namespace, shot.id);
            const row = await tx.getFirstAsync<{ data: string }>(
              'SELECT data FROM shot_history WHERE machine_id = ? AND shot_id = ?', machineId, key,
            );
            const saved = row ? JSON.parse(row.data) as Entry | null : undefined;
            if (saved === null) continue; // A local deletion survives a rescan of the firmware ring.
            const merged = mergeEntry(saved, shot);
            const data = JSON.stringify(merged);
            if (data === row?.data) continue;
            await tx.runAsync(`
              INSERT INTO shot_history (machine_id, shot_id, data) VALUES (?, ?, ?)
              ON CONFLICT (machine_id, shot_id) DO UPDATE SET data = excluded.data
            `, machineId, key, data);
            changed ||= 'outcome' in merged || (merged.curve.at(-1)?.t ?? 0) >= 5000;
          }
        });
        return changed;
      });
    },

    remove(machineId: string, shotId: string) {
      return write(() => database.withExclusiveTransactionAsync(async (tx) => {
        await tx.runAsync(`
          UPDATE shot_history SET data = 'null' WHERE machine_id = ? AND shot_id = ?
        `, machineId, shotId);
      }));
    },

    discardCapture(machineId: string, namespace: bigint, shotId: string) {
      return write(() => database.withExclusiveTransactionAsync(async (tx) => {
        await tx.runAsync(`
          DELETE FROM shot_history WHERE machine_id = ? AND shot_id = ?
          AND data <> 'null' AND json_type(data, '$.outcome') IS NULL
        `, machineId, storedId(namespace, shotId));
      }));
    },
  };
}
