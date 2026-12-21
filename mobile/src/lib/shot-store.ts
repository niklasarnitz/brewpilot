import * as SQLite from 'expo-sqlite';
import { createShotHistory } from '@/lib/shot-history';
import type { Shot } from '@/lib/shots';

// Shot history per machine name. Rows hold the merged shot as JSON, so live curves survive restarts.
let opened: Promise<SQLite.SQLiteDatabase> | undefined;
let history: ReturnType<typeof createShotHistory> | undefined;

function db() {
  opened ??= SQLite.openDatabaseAsync('shots.db').then(async (database) => {
    await database.execAsync(`
      PRAGMA journal_mode = WAL;
      CREATE TABLE IF NOT EXISTS shots (
        machine TEXT NOT NULL,
        key TEXT NOT NULL,
        data TEXT NOT NULL,
        PRIMARY KEY (machine, key)
      );
    `);
    return database;
  }).catch((error: unknown) => {
    opened = undefined;
    throw error;
  });
  return opened;
}

export function openShotHistory() {
  history ??= db().then(createShotHistory).catch((error: unknown) => {
    history = undefined;
    throw error;
  });
  return history;
}

export async function loadShots(machine: string) {
  const rows = await (
    await db()
  ).getAllAsync<{ data: string }>("SELECT data FROM shots WHERE machine = ? AND data <> 'null'", machine);
  return rows.map((row) => JSON.parse(row.data) as Shot);
}

export async function loadShotArchive() {
  const rows = await (await db()).getAllAsync<{ machine: string; data: string }>(
    "SELECT machine, data FROM shots WHERE data <> 'null' ORDER BY machine",
  );
  return rows.map(({ machine, data }) => ({ machine, shot: JSON.parse(data) as Shot }));
}

// Replaces the machine's rows with the merged list, which can drop a live entry its record absorbed.
export async function saveShots(machine: string, shots: Shot[]) {
  const database = await db();
  let visible = shots;
  await database.withExclusiveTransactionAsync(async (tx) => {
    const removed = await tx.getAllAsync<{ key: string }>("SELECT key FROM shots WHERE machine = ? AND data = 'null'", machine);
    const keys = new Set(removed.map(({ key }) => key));
    visible = shots.filter((shot) => !keys.has(shot.key));
    await tx.runAsync("DELETE FROM shots WHERE machine = ? AND data <> 'null'", machine);
    for (const shot of visible)
      await tx.runAsync(
        'INSERT INTO shots (machine, key, data) VALUES (?, ?, ?)',
        machine,
        shot.key,
        JSON.stringify(shot),
      );
  });
  return visible;
}

export async function removeArchivedShot(machine: string, key: string) {
  await (await db()).runAsync(`
    INSERT INTO shots (machine, key, data) VALUES (?, ?, 'null')
    ON CONFLICT (machine, key) DO UPDATE SET data = excluded.data
  `, machine, key);
}
