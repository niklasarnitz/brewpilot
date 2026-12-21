import type { SQLiteDatabase } from 'expo-sqlite';
import type { Sample, Shot } from '@/lib/shots';

// The transport supplies an opaque firmware ID for both the capture and the summary.
export type IdentifiedShot = Omit<Shot, 'key'> & { id: string };
export type ShotCapture = { id: string; curve: Sample[] };
type Entry = IdentifiedShot | ShotCapture;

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
  if (!('outcome' in incoming)) {
    return saved ? { ...saved, curve: curve ?? incoming.curve } : incoming;
  }
  const previous = saved && 'outcome' in saved ? saved : undefined;
  const settled = previous?.outcome != null && incoming.outcome === null;
  const primary = settled ? previous : incoming;
  const fallback = settled ? incoming : previous;
  return { ...primary, time: primary.time ?? fallback?.time ?? null, curve };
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
      const rows = await database.getAllAsync<{ data: string }>(
        'SELECT data FROM shot_history WHERE machine_id = ?', machineId,
      );
      return rows.flatMap(({ data }) => {
        const entry = JSON.parse(data) as Entry | null;
        return entry && 'outcome' in entry ? [{ ...entry, key: entry.id }] : [];
      }).sort(
        (a, b) => (b.time ?? -1) - (a.time ?? -1) || (b.boot ?? 0) - (a.boot ?? 0) ||
          (b.seq ?? 0) - (a.seq ?? 0),
      );
    },

    // Merge a delta, never replace the local history with the controller's bounded window.
    merge(machineId: string, incoming: readonly Entry[]) {
      if (!incoming.length) return Promise.resolve(false);
      return write(async () => {
        let changed = false;
        await database.withExclusiveTransactionAsync(async (tx) => {
          for (const shot of incoming) {
            const row = await tx.getFirstAsync<{ data: string }>(
              'SELECT data FROM shot_history WHERE machine_id = ? AND shot_id = ?', machineId, shot.id,
            );
            const saved = row ? JSON.parse(row.data) as Entry | null : undefined;
            if (saved === null) continue; // A local deletion survives a rescan of the firmware ring.
            const merged = mergeEntry(saved, shot);
            const data = JSON.stringify(merged);
            if (data === row?.data) continue;
            await tx.runAsync(`
              INSERT INTO shot_history (machine_id, shot_id, data) VALUES (?, ?, ?)
              ON CONFLICT (machine_id, shot_id) DO UPDATE SET data = excluded.data
            `, machineId, shot.id, data);
            changed ||= 'outcome' in merged;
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

    discardCapture(machineId: string, shotId: string) {
      return write(() => database.withExclusiveTransactionAsync(async (tx) => {
        await tx.runAsync(`
          DELETE FROM shot_history WHERE machine_id = ? AND shot_id = ?
          AND data <> 'null' AND json_type(data, '$.outcome') IS NULL
        `, machineId, shotId);
      }));
    },
  };
}
