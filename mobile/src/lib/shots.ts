export const minimumShotMs = 5000; // Shorter extractions are flushes, not shots.

// One sample of a shot the app watched: ms since the valve opened, scale grams, flow meter pulses.
// Controller samples also carry their lossless position in the firmware ring. The app adds the settling
// ones, read from the scale after the valve closed.
export type Sample = { t: number; grams: number | null; pulses: number; index?: string; settling?: true };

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

// A group extracting right now as reported by the controller. start is Unix ms.
export type LiveShot = {
  group: number;
  button: number;
  start: number;
  pulses: number;
  target: number;
  grams: number | null;
  curve: Sample[];
};

// The last weighed shot of a group. Its card stays until the user closes it or the next pull starts.
export type FinishedShot = {
  key: string;
  group: number;
  button: number;
  seconds: number;
  curve: Sample[];
};

// The weight line in grams. Empty when no scale weighed the shot.
export function weightsOf(curve: Sample[]) {
  return curve.flatMap(({ t, grams }) => grams === null ? [] : [{ t, v: grams }]);
}

// Round axis from zero with at most four steps. It covers the minimum even if the values stay below it.
export function chartAxis(value: number, minimum: number, steps: readonly number[]) {
  const needed = Math.max(value, minimum);
  const step = steps.find((size) => needed / size <= 4) ?? steps[steps.length - 1];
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
