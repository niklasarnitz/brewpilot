import type { Snapshot } from '@/ble/protocol';
import type { Sample, Shot } from '@/lib/shots';

// A group extracting right now, as the app watches it. start is Unix ms.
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

type Scale = { mode: number; targets: number[]; grams: number | null; owner?: number; phase?: string };

// Follows the shots of both groups through status and scale notifications. now is Unix ms.
// Both feeds return the live shots when they changed. buttons are the protocol's button labels.
export function shotRecorder(buttons: string[]) {
  const running: (LiveShot | undefined)[] = [undefined, undefined];
  let scale: Scale | undefined;
  // On legacy machines, once ownership becomes ambiguous, the remaining pour
  // might not be the one on the scale even after the other group stops.
  let legacyOwner = 0;
  function weighs(group: number, status: Scale) {
    return status.owner === undefined
      ? group === legacyOwner
      : status.owner === group && status.phase === 'running';
  }
  const live = () => running.flatMap((shot) => (shot ? [{ ...shot }] : []));

  // Like the firmware, keep shots that ran water for at least 5 s. Its record replaces these
  // values when it arrives; the curve stays.
  function finish(shot: LiveShot, now: number, boot: number | null, uptime: number): Shot[] {
    const duration = Math.round((now - shot.start) / 100);
    if (duration < 50) return [];
    const byWeight = scale?.owner === undefined ? scale?.mode === 1 : shot.curve.length > 0;
    return [
      {
        key: `live-${shot.group}-${shot.start}`,
        boot,
        seq: null,
        uptime,
        time: now,
        group: shot.group,
        button: shot.button,
        outcome: null,
        byWeight,
        programming: shot.programming,
        duration,
        pulses: shot.pulses,
        targetPulses: shot.target,
        targetWeight: byWeight && scale?.mode === 1 && shot.button < 4 ? scale.targets[shot.button] : 0,
        weight: shot.grams === null ? null : Math.round(shot.grams * 10),
        correction: 0,
        curve: shot.curve.some((s) => s.grams !== null) ? shot.curve : undefined,
      },
    ];
  }

  return {
    // A scale sample belongs to at most one shot, even with both M29 valves open.
    sample(status: Scale, now: number) {
      scale = status;
      if (!running.some(Boolean)) return;
      for (const shot of running) {
        if (!shot) continue;
        if (!weighs(shot.group, status)) {
          shot.grams = null;
          continue;
        }
        shot.grams = status.grams;
        shot.curve.push({ t: now - shot.start, grams: status.grams, pulses: shot.pulses });
      }
      return live();
    },

    // A live shot is a group extraction outside backflush and flow meter calibration.
    // calibrating is the group whose flow meter is being calibrated, else 0; boot is the
    // machine's power-on count once the history reported it.
    status(state: Snapshot, now: number, calibrating: number, boot: number | null) {
      const finished: Shot[] = [];
      let changed = false;
      const ambiguous = calibrating !== 0 || state.groups.some((g) => g.taring || g.settling) ||
        state.groups.filter((g) => g.extracting && !g.cycle).length > 1;
      if (ambiguous) legacyOwner = 0;
      state.groups.forEach((g, i) => {
        const button = buttons.indexOf(g.button);
        const pouring = g.extracting && !g.cycle && button <= 5 && calibrating !== i + 1;
        const shot = running[i];
        if (pouring && !shot) {
          if (!ambiguous) legacyOwner = i + 1;
          running[i] = {
            group: i + 1,
            button: Math.min(button, 4),
            start: now,
            pulses: g.pulses,
            target: g.target,
            grams: scale && weighs(i + 1, scale) ? scale.grams : null,
            programming: state.programming !== 'Off',
            curve: [],
          };
        } else if (pouring && shot && (shot.pulses !== g.pulses || shot.target !== g.target)) {
          shot.pulses = g.pulses;
          shot.target = g.target;
        } else if (!pouring && shot) {
          running[i] = undefined;
          finished.push(...finish(shot, now, boot, state.uptime));
        } else return;
        changed = true;
      });
      return { live: changed ? live() : undefined, finished };
    },
  };
}
