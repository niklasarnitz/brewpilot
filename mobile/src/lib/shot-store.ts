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
  ).getAllAsync<{ data: string }>('SELECT data FROM shots WHERE machine = ?', machine);
  return rows.map((row) => JSON.parse(row.data) as Shot);
}

export async function loadShotArchive() {
  const rows = await (await db()).getAllAsync<{ machine: string; data: string }>(
    'SELECT machine, data FROM shots ORDER BY machine',
  );
  return rows.map(({ machine, data }) => ({ machine, shot: JSON.parse(data) as Shot }));
}

// Replaces the machine's rows with the merged list, which can drop a live entry its record absorbed.
export async function saveShots(machine: string, shots: Shot[]) {
  const database = await db();
  await database.withExclusiveTransactionAsync(async (tx) => {
    await tx.runAsync('DELETE FROM shots WHERE machine = ?', machine);
    for (const shot of shots)
      await tx.runAsync(
        'INSERT INTO shots (machine, key, data) VALUES (?, ?, ?)',
        machine,
        shot.key,
        JSON.stringify(shot),
      );
  });
}
