import type { SQLiteDatabase } from 'expo-sqlite';
import type { Sample, Shot } from '@/lib/shots';

// The transport supplies an opaque firmware ID for both the capture and the summary.
export type IdentifiedShot = Omit<Shot, 'key'> & { id: string };
type SavedShot = IdentifiedShot & Pick<Shot, 'key'>;

function mergeCurve(saved?: Sample[], incoming?: Sample[]) {
  if (!incoming?.length) return saved;
  if (!saved?.length) return incoming;

  const samples = new Map(saved.map((sample) => [sample.t, sample]));
  for (const sample of incoming) {
    const previous = samples.get(sample.t);
    if (!previous || (previous.grams === null && sample.grams !== null)) {
      samples.set(sample.t, sample);
    }
  }
  return [...samples.values()].sort((a, b) => a.t - b.t);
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

  let writes = Promise.resolve();
  return {
    async load(machineId: string) {
      const rows = await database.getAllAsync<{ data: string }>(
        'SELECT data FROM shot_history WHERE machine_id = ?', machineId,
      );
      return rows.map(({ data }) => JSON.parse(data) as SavedShot).sort(
        (a, b) => (b.time ?? -1) - (a.time ?? -1) || (b.boot ?? 0) - (a.boot ?? 0) ||
          (b.seq ?? 0) - (a.seq ?? 0),
      );
    },

    // Merge a delta, never replace the local history with the controller's bounded window.
    merge(machineId: string, incoming: readonly IdentifiedShot[]) {
      if (incoming.length === 0) return Promise.resolve();
      const write = writes.then(() => database.withExclusiveTransactionAsync(async (tx) => {
        for (const shot of incoming) {
          const row = await tx.getFirstAsync<{ data: string }>(
            'SELECT data FROM shot_history WHERE machine_id = ? AND shot_id = ?', machineId, shot.id,
          );
          const saved = row ? JSON.parse(row.data) as SavedShot : undefined;
          // Prefer settled firmware fields in either arrival order. Samples use shot-relative time.
          const [primary, fallback] = saved?.outcome != null && shot.outcome === null
            ? [saved, shot] : [shot, saved];
          const merged: SavedShot = {
            ...primary,
            key: shot.id,
            time: primary.time ?? fallback?.time ?? null,
            curve: mergeCurve(saved?.curve, shot.curve),
          };
          await tx.runAsync(`
            INSERT INTO shot_history (machine_id, shot_id, data) VALUES (?, ?, ?)
            ON CONFLICT (machine_id, shot_id) DO UPDATE SET data = excluded.data
          `, machineId, shot.id, JSON.stringify(merged));
        }
      }));
      writes = write.catch(() => undefined);
      return write;
    },
  };
}
