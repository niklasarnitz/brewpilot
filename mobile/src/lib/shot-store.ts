import * as SQLite from 'expo-sqlite';
import { createShotHistory } from '@/lib/shot-history';

let history: ReturnType<typeof createShotHistory> | undefined;

export function openShotHistory() {
  history ??= SQLite.openDatabaseAsync('shots.db').then(async (database) => {
    await database.execAsync('PRAGMA journal_mode = WAL;');
    return createShotHistory(database);
  }).catch((error: unknown) => {
    history = undefined;
    throw error;
  });
  return history;
}
