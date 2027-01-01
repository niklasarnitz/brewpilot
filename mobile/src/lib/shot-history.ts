import type { SQLiteDatabase } from 'expo-sqlite';
import type { DeletedShot, Sample, Shot } from '@/lib/shots';

// The capture and the summary share the same firmware ID.
export type IdentifiedShot = Omit<Shot, 'key'> & { curve?: Sample[]; id: string; start?: number };
export type ShotCapture = { button?: number; curve: Sample[]; group?: number; id: string; start?: number };
type Entry = IdentifiedShot | ShotCapture;
// What stays of a deleted shot, so that a sync doesn't bring it back. Group 0 is unknown.
type Deletion = Omit<DeletedShot, 'key'> | null;
// Without the curve, which is read when its shot is opened.
export type StoredShot = DeletedShot | Shot;
type Changes = ReadonlyMap<string, StoredShot | undefined>;
type Listener = (machineId: string, changes: Changes) => void;

// Keep the same table so unnamespaced rows remain readable without ever matching a new reply.
export const storedId = (namespace: bigint, id: string) => `${namespace}:${id}`;

const isDeletion = (entry: Deletion | Entry): entry is Deletion => !entry || 'deleted' in entry;

function deletionOf(entry?: Deletion | Entry): Deletion {
  return entry ? {
    deleted: true, boot: 'boot' in entry ? entry.boot : null, group: entry.group ?? 0, seq: 'seq' in entry ? entry.seq : null,
  } : null;
}

// Undefined for data that cannot be read. The next sync overwrites it.
function parseEntry(data?: string): Deletion | Entry | undefined {
  if (data === undefined) return undefined;
  try {
    const entry = JSON.parse(data) as Deletion | Entry;
    if (isDeletion(entry) || Array.isArray(entry.curve)) return entry;
    return 'outcome' in entry ? { ...entry, curve: undefined } : undefined;
  } catch {
    return undefined;
  }
}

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
      ...incoming, group: saved?.group ?? incoming.group, button: saved?.button ?? incoming.button, start, curve: curve ?? incoming.curve,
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
  const last = capture.curve.findLast((sample) => !sample.settling);
  // An open or abandoned window proves only a lower bound on the shot's duration.
  if (!last || last.t < 5000) return;
  return {
    key, boot: null, seq: null, uptime: null, time: capture.start === undefined ? null : capture.start + last.t,
    estimatedTime: capture.start === undefined ? undefined : true, incomplete: true,
    group: capture.group ?? 0, button: capture.button ?? -1, outcome: null,
    duration: Math.floor(last.t / 100), pulses: last.pulses, weight: null,
    byWeight: false, programming: false, targetPulses: 0, targetWeight: 0, correction: 0,
  };
}

function storedShot(key: string, entry: Deletion | Entry): StoredShot | undefined {
  if (isDeletion(entry)) return { key, deleted: true, boot: entry?.boot ?? null, group: entry?.group ?? 0, seq: entry?.seq ?? null };
  if (!('outcome' in entry)) return captureRow(key, entry);
  const { curve, ...shot } = entry;
  return { ...shot, key };
}

const byNumber = (a: StoredShot, b: StoredShot) => (a.boot ?? 0) - (b.boot ?? 0) || (a.seq ?? 0) - (b.seq ?? 0);
const byKey = (a: StoredShot, b: StoredShot) => Number(a.key > b.key) - Number(a.key < b.key);
const newestNumberFirst = (a: StoredShot, b: StoredShot) => byNumber(b, a) || byKey(a, b);
const timeOf = (shot: StoredShot) => 'deleted' in shot ? -1 : shot.time ?? -1;

const compareShots = (a: StoredShot, b: StoredShot) => timeOf(b) - timeOf(a) || newestNumberFirst(a, b);

export function applyShotChanges(shots: readonly StoredShot[], changes: Changes) {
  const updated = [...changes.values()].filter((shot) => shot !== undefined).sort(compareShots);
  const next: StoredShot[] = [];
  let index = 0;
  for (const shot of shots) {
    if (changes.has(shot.key)) continue;
    while (index < updated.length && compareShots(updated[index], shot) < 0) next.push(updated[index++]);
    next.push(shot);
  }
  while (index < updated.length) next.push(updated[index++]);
  return next;
}

const idOf = ({ key }: StoredShot) => BigInt(key.slice(key.lastIndexOf(':') + 1));

// The app watched the unnumbered shots, but never got their numbers. Tells between which numbered ones each can belong:
// above index after and up to index until. IDs follow the start of the shots and numbers their end. Shots of one group
// never overlap, and a reboot ends all groups, even when the capture's group is unknown.
function placeUnnumbered(numbered: readonly StoredShot[], unnumbered: readonly StoredShot[]) {
  if (unnumbered.length === 0) return [];
  const ids = new Map([...numbered, ...unnumbered].map((shot) => [shot, idOf(shot)]));
  const ended = new Map<StoredShot, bigint>();
  const nextOf = new Map<number, bigint>();
  for (const [shot, id] of [...ids].sort(([, a], [, b]) => Number(b > a) - Number(b < a))) {
    const next = shot.group ? nextOf.get(shot.group) : undefined;
    const nextBoot = ((id >> 32n) + 1n) << 32n;
    ended.set(shot, next !== undefined && next < nextBoot ? next : nextBoot);
    nextOf.set(shot.group, id);
  }
  // Whether a ended before b started.
  function precedes(a: StoredShot, b: StoredShot) {
    const end = ended.get(a);
    const start = ids.get(b);
    return end !== undefined && start !== undefined && end <= start;
  }
  return unnumbered.map((shot) => {
    const until = numbered.findIndex((other) => precedes(shot, other));
    return { after: numbered.findLastIndex((other) => precedes(other, shot)), until: until === -1 ? Infinity : until };
  }).sort((a, b) => a.until - b.until);
}

// What the history shows, newest first, and how many shots are missing below a listed one, by its key.
//
// The machine numbers its shots one by one, so a jump between two listed shots shows how many never reached the
// app. Shots before the first one are unknown, and so are those between two namespaces, because an erased machine
// starts again at 1. The count is a minimum: a machine that lost power before saving a shot uses its number again
// after the restart, and the app cannot tell how many numbers it used twice.
export function listShots(stored: readonly StoredShot[]) {
  const histories = new Map<string, { numbered: StoredShot[]; unnumbered: StoredShot[] }>();
  for (const shot of stored) {
    const namespace = shot.key.slice(0, Math.max(0, shot.key.lastIndexOf(':')));
    const history = histories.get(namespace) ?? { numbered: [], unnumbered: [] };
    histories.set(namespace, history);
    (shot.seq === null ? history.unnumbered : history.numbered).push(shot);
  }

  // Without a clock a shot has no time. It goes next to the shot numbered before it, or else after it.
  const placed = new Map<string, number>();
  for (const { numbered } of histories.values()) {
    numbered.sort(byNumber);
    let time = numbered.map(timeOf).find((known) => known >= 0) ?? -1;
    for (const shot of numbered) {
      if (timeOf(shot) >= 0) time = timeOf(shot);
      else if (time >= 0 && !('deleted' in shot)) placed.set(shot.key, time);
    }
  }
  const shots = stored.filter((shot): shot is Shot => !('deleted' in shot));
  if (placed.size > 0) {
    const placeOf = (shot: Shot) => placed.get(shot.key) ?? timeOf(shot);
    shots.sort((a, b) => placeOf(b) - placeOf(a) || newestNumberFirst(a, b));
  }

  const missing = new Map<string, number>();
  const position = new Map(shots.map(({ key }, i) => [key, i]));
  for (const { numbered, unnumbered } of histories.values()) {
    // Each fills one jump, those that must come earliest first.
    const unplaced = placeUnnumbered(numbered, unnumbered);
    let previous: StoredShot | undefined;
    let count = 0;
    // The lowest listed shot since the last gap, which goes below it: shots of two groups that end together can be
    // listed in another order than they are numbered.
    let lowest: string | undefined;
    let gap = 0;
    for (const [i, shot] of numbered.entries()) {
      const jump = previous ? (shot.seq ?? 0) - (previous.seq ?? 0) - 1 : 0;
      // Shots below the first listed one are unknown, so they take no watched shot either.
      if (lowest !== undefined && jump > 0) {
        count += jump;
        for (const place of unplaced.filter(({ after, until }) => after < i && i <= until).slice(0, jump)) {
          unplaced.splice(unplaced.indexOf(place), 1);
          count--;
        }
      }
      previous = shot;
      if ('deleted' in shot) continue;
      if (lowest === undefined) lowest = shot.key;
      else if (count) {
        if (gap) missing.set(lowest, gap);
        lowest = shot.key;
        gap = count;
      } else if ((position.get(shot.key) ?? 0) > (position.get(lowest) ?? 0)) lowest = shot.key;
      count = 0;
    }
    if (lowest !== undefined && gap) missing.set(lowest, gap);
  }
  return { shots, missing };
}

export async function createShotHistory(database: Pick<
  SQLiteDatabase, 'execAsync' | 'getAllAsync' | 'withExclusiveTransactionAsync'
>) {
  // Earlier app versions kept shots by display name in a `shots` table. The app no longer
  // reads it: a name can belong to several machines, so those rows have no factory ID.
  await database.execAsync(`
    CREATE TABLE IF NOT EXISTS shot_history (
      machine_id TEXT NOT NULL,
      shot_id TEXT NOT NULL,
      data TEXT NOT NULL,
      PRIMARY KEY (machine_id, shot_id)
    );
  `);

  const listeners = new Set<Listener>();
  function publish(machineId: string, changes: Changes) {
    if (changes.size > 0) for (const listen of listeners) listen(machineId, changes);
  }

  let tail: Promise<unknown> = Promise.resolve();
  function serialize<T>(job: () => Promise<T>) {
    const next = tail.then(job);
    tail = next.catch(() => undefined);
    return next;
  }

  return {
    subscribe(listener: Listener) {
      listeners.add(listener);
      return () => { listeners.delete(listener); };
    },

    load(machineId: string) {
      // A full read and subsequent notifications must follow the same commit order.
      return serialize(async () => {
        // Only a capture without a summary needs its curve here, for its duration.
        const rows = await database.getAllAsync<{ data: string; key: string }>(`
          SELECT shot_id AS key,
            CASE WHEN json_type(data, '$.outcome') IS NULL THEN data ELSE json_remove(data, '$.curve') END AS data
          FROM shot_history WHERE machine_id = ? AND json_valid(data)
        `, machineId);
        return rows.flatMap(({ key, data }) => {
          const entry = parseEntry(data);
          return entry === undefined ? [] : storedShot(key, entry) ?? [];
        }).sort(compareShots);
      });
    },

    // Undefined if the shot has no curve or is deleted.
    curve(machineId: string, shotId: string) {
      return serialize(async () => {
        const [row] = await database.getAllAsync<{ data: string }>(
          'SELECT data FROM shot_history WHERE machine_id = ? AND shot_id = ?', machineId, shotId,
        );
        const entry = parseEntry(row?.data);
        return entry && !isDeletion(entry) ? entry.curve : undefined;
      });
    },

    // Merge a delta, never replace the local history with the controller's bounded window.
    merge(machineId: string, namespace: bigint, incoming: readonly Entry[]) {
      if (incoming.length === 0) return Promise.resolve();
      return serialize(async () => {
        const changes = new Map<string, StoredShot | undefined>();
        await database.withExclusiveTransactionAsync(async (tx) => {
          for (const shot of incoming) {
            const key = storedId(namespace, shot.id);
            const row = await tx.getFirstAsync<{ data: string }>(
              'SELECT data FROM shot_history WHERE machine_id = ? AND shot_id = ?', machineId, key,
            );
            const saved = parseEntry(row?.data);
            // A local deletion survives a rescan of the firmware ring. It only takes over the shot's number.
            let merged: Deletion | Entry;
            if (saved !== undefined && isDeletion(saved)) {
              merged = saved;
              if (saved?.seq == null) merged = deletionOf({ ...shot, group: shot.group || saved?.group || 0 });
            } else merged = mergeEntry(saved, shot);
            const data = JSON.stringify(merged);
            if (data === row?.data) continue;
            await tx.runAsync(`
              INSERT INTO shot_history (machine_id, shot_id, data) VALUES (?, ?, ?)
              ON CONFLICT (machine_id, shot_id) DO UPDATE SET data = excluded.data
            `, machineId, key, data);
            const stored = storedShot(key, JSON.parse(data) as Deletion | Entry);
            if (stored || (saved && storedShot(key, saved))) changes.set(key, stored);
          }
        });
        publish(machineId, changes);
      });
    },

    remove(machineId: string, shotId: string) {
      return serialize(async () => {
        const changes = new Map<string, StoredShot | undefined>();
        await database.withExclusiveTransactionAsync(async (tx) => {
          const row = await tx.getFirstAsync<{ data: string }>(
            'SELECT data FROM shot_history WHERE machine_id = ? AND shot_id = ?', machineId, shotId,
          );
          const deletion = deletionOf(parseEntry(row?.data));
          await tx.runAsync(`
            UPDATE shot_history SET data = ? WHERE machine_id = ? AND shot_id = ?
          `, JSON.stringify(deletion), machineId, shotId);
          changes.set(shotId, storedShot(shotId, deletion));
        });
        publish(machineId, changes);
      });
    },

    discardCapture(machineId: string, namespace: bigint, shotId: string) {
      const key = storedId(namespace, shotId);
      return serialize(async () => {
        let removed = 0;
        await database.withExclusiveTransactionAsync(async (tx) => {
          const row = await tx.getFirstAsync<{ data: string }>(
            'SELECT data FROM shot_history WHERE machine_id = ? AND shot_id = ?', machineId, key,
          );
          const saved = parseEntry(row?.data);
          if (saved !== undefined && (isDeletion(saved) || 'outcome' in saved)) return;
          const result = await tx.runAsync('DELETE FROM shot_history WHERE machine_id = ? AND shot_id = ?', machineId, key);
          removed = result.changes;
        });
        if (removed) publish(machineId, new Map([[key, undefined]]));
      });
    },
  };
}
