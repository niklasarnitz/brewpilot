export const minimumShotMs = 5000; // Shorter ones are flushes, not shots.

// One sample of a shot the app watched: ms since the valve opened, scale grams, flow meter pulses.
// Controller samples also carry their lossless position in the firmware ring. The app adds the settling
// ones, read from the scale after the valve closed.
export type Sample = { grams: number | null; index?: string; pulses: number; settling?: true; t: number };

// Weights and durations keep the firmware units: tenths of a gram and of a second.
export type Shot = {
  boot: number | null;
  button: number;
  byWeight: boolean;
  correction: number;
  duration: number;
  estimatedTime?: boolean;
  group: number;
  incomplete?: boolean;
  key: string;
  outcome: number | null;
  programming: boolean;
  pulses: number;
  seq: number | null;
  targetPulses: number;
  targetWeight: number;
  // Unix ms at shot end, null when unknown.
  time: number | null;
  uptime: number | null;
  weight: number | null;
};

// Keeps the number of a shot the user deleted, so that it doesn't count as missing. Group 0 is unknown.
export type DeletedShot = Pick<Shot, 'boot' | 'group' | 'key' | 'seq'> & { deleted: true };

// A shot running right now as reported by the controller. start is Unix ms.
export type LiveShot = {
  button: number;
  curve: Sample[];
  grams: number | null;
  group: number;
  pulses: number;
  start: number;
  target: number;
};

// The last shot of a group that the app watched. start is Unix ms. Its card stays until the user closes it or the next
// shot finishes. Flushes don't count.
export type FinishedShot = {
  button: number;
  closed?: boolean;
  curve: Sample[];
  group: number;
  key: string;
  ranAgain?: true; // The group has started another shot or flush since.
  seconds: number;
  start: number;
};

// The weight line in grams. Empty when no scale weighed the shot.
export function weightsOf(curve: Sample[]) {
  return curve.flatMap(({ t, grams }) => grams === null ? [] : [{ t, v: grams }]);
}

// Seconds in whole tenths, cut off like the machine does, so that the time stays when its record arrives.
export const wholeTenths = (seconds: number) => Math.floor(Math.round(seconds * 1000) / 100);

// Whether samples are missing at the start, in between or at the end of a shot this long.
export function samplesMissing(curve: Sample[], seconds: number) {
  const last = curve.at(-1);
  return !!last && (seconds * 1000 - last.t > 1000 || curve.some((sample, i) => {
    const previous = curve[i - 1];
    if (!previous) return sample.index === undefined ? sample.t > 0 : sample.index !== '0';
    if (sample.index === undefined || previous.index === undefined) return sample.t - previous.t > 1000;
    return BigInt(sample.index) !== BigInt(previous.index) + 1n;
  }));
}

// Round axis from zero with at most four steps. It covers the minimum even if the values stay below it.
export function chartAxis(value: number, minimum: number, steps: readonly number[]) {
  const needed = Math.max(value, minimum);
  const step = steps.find((size) => needed / size <= 4) ?? steps.at(-1) ?? needed;
  return { step, top: Math.ceil(needed / step) * step };
}

// Grams per second between samples about a second apart, for the flow line.
export function flowOf(curve: Sample[]) {
  const points: { t: number; v: number }[] = [];
  let from = 0;
  for (let i = 0; i < curve.length; i++) {
    const b = curve[i];
    if (b.grams === null) continue;
    while (from < i && (curve[from].grams === null || b.t - curve[from].t > 1000)) from++;
    const a = curve[from];
    if (a === b || a.grams === null || b.t - a.t < 500) continue;
    points.push({ t: b.t, v: Math.max(0, ((b.grams - a.grams) * 1000) / (b.t - a.t)) });
  }
  return points;
}
