// One sample of a shot the app watched: ms since the valve opened, scale grams, flow meter pulses.
// Controller samples also carry their lossless position in the firmware ring.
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

// A group extracting right now as reported by the controller. start is Unix ms.
export type LiveShot = {
  group: number;
  button: number;
  start: number;
  pulses: number;
  target: number;
  grams: number | null;
  programming: boolean;
  curve: Sample[];
};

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
