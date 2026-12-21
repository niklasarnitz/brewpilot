import type { ShotRecord } from '@/ble/protocol';

// One sample of a shot the app watched: ms since the valve opened, scale grams, flow meter pulses.
// Protocol 3 samples also carry their lossless position in the firmware ring.
export type Sample = { t: number; grams: number | null; pulses: number; index?: string };

// Weights and durations keep the firmware units: tenths of a gram and of a second.
export type Shot = {
  key: string;
  boot: number | null;
  seq: number | null;
  uptime: number | null;
  // Unix ms at shot end, null when unknown.
  time: number | null;
  estimatedTime?: boolean;
  incomplete?: boolean;
  group: number;
  button: number;
  outcome: number | null;
  byWeight: boolean;
  programming: boolean;
  duration: number;
  pulses: number;
  targetPulses: number;
  targetWeight: number;
  weight: number | null;
  correction: number;
  curve?: Sample[];
};

// An erased or reflashed machine counts boot and seq from 1 again, so they do not name a shot
// on their own. Rows stored as "boot-seq" by older app versions still match through same().
export function shotKey({ boot, seq, uptime, duration }: ShotRecord) {
  return `${boot}-${seq}-${uptime}-${duration}`;
}

// Unix time when the firmware had SNTP, else counted back from the current uptime of the same boot.
export function resolveTime(
  record: Pick<ShotRecord, 'unix' | 'boot' | 'uptime'>,
  now: { ms: number; boot: number; uptime: number },
) {
  if (record.unix) return record.unix * 1000;
  if (record.boot === now.boot && now.uptime >= record.uptime)
    return now.ms - (now.uptime - record.uptime) * 1000;
  return null;
}

export function fromRecord(
  record: ShotRecord,
  now: { ms: number; boot: number; uptime: number },
): Shot {
  const { seq, boot, uptime, unix, ...fields } = record;
  return { ...fields, key: shotKey(record), seq, boot, uptime, time: resolveTime({ unix, boot, uptime }, now) };
}

// A firmware record never changes, so two copies agree on uptime and duration as well.
// A live shot and its firmware record end on the same group within a few seconds of uptime.
function same(a: Shot, b: Shot) {
  if (a.seq !== null && b.seq !== null)
    return a.boot === b.boot && a.seq === b.seq && a.uptime === b.uptime && a.duration === b.duration;
  return (
    a.boot !== null &&
    a.boot === b.boot &&
    a.group === b.group &&
    a.uptime !== null &&
    b.uptime !== null &&
    Math.abs(a.uptime - b.uptime) <= 5
  );
}

// The firmware record supplies the settled values and its key; the app adds the curve and,
// without SNTP, the time it saw. Newest first, unknown times last.
export function mergeShots(list: Shot[], incoming: Shot[]) {
  const result = [...list];
  for (const shot of incoming) {
    const index = result.findIndex((old) => old.key === shot.key || same(old, shot));
    if (index < 0) {
      result.push(shot);
      continue;
    }
    const old = result[index];
    const [record, live] = shot.seq !== null || old.seq === null ? [shot, old] : [old, shot];
    result[index] = {
      ...record,
      time: record.time ?? live.time,
      curve: record.curve ?? live.curve,
    };
  }
  return result.sort(
    (a, b) => (b.time ?? -1) - (a.time ?? -1) || (b.boot ?? 0) - (a.boot ?? 0) || (b.seq ?? 0) - (a.seq ?? 0),
  );
}

// Grams per second between samples about a second apart, for the flow line.
export function flowOf(curve: Sample[]) {
  const points: { t: number; flow: number }[] = [];
  let from = 0;
  for (let i = 0; i < curve.length; i++) {
    const b = curve[i];
    if (b.grams === null) continue;
    while (from < i && (curve[from].grams === null || b.t - curve[from].t > 1000)) from++;
    const a = curve[from];
    if (a === b || a.grams === null || b.t - a.t < 500) continue;
    points.push({ t: b.t, flow: Math.max(0, ((b.grams - a.grams) * 1000) / (b.t - a.t)) });
  }
  return points;
}
