import { useEffect, useRef } from 'react';
import type { LiveActivity } from 'expo-widgets';
import { buttons } from '@/ble/protocol';
import type { LiveShot } from '@/hooks/use-machine';
import { shotActivity, type ShotActivityProps } from '@/lib/shot-activity';

type Running = { activity: LiveActivity<ShotActivityProps>; props: ShotActivityProps; sent: number };

function propsOf(shot: LiveShot, meters: boolean): ShotActivityProps {
  return {
    group: shot.group,
    start: shot.start,
    weight: shot.grams === null ? '– g' : `${shot.grams.toFixed(1)} g`,
    detail: meters
      ? `${shot.pulses}${shot.target ? ` / ${shot.target}` : ''} pulses`
      : buttons[shot.button],
  };
}

// One Live Activity per running shot (iOS). Updates arrive only while iOS keeps the app's
// Bluetooth connection alive, which the bluetooth-central background mode allows when locked.
export function useShotActivity(live: LiveShot[], meters: boolean) {
  const running = useRef(new Map<number, Running>());

  useEffect(() => {
    // Activities left over from a previous run of the app cannot be updated any more.
    for (const old of shotActivity?.getInstances() ?? []) void old.end('immediate').catch(() => {});
    const current = running.current;
    return () => {
      for (const { activity } of current.values()) void activity.end('immediate').catch(() => {});
      current.clear();
    };
  }, []);

  useEffect(() => {
    if (!shotActivity) return;
    const current = running.current;
    const now = Date.now();
    for (const shot of live) {
      const props = propsOf(shot, meters);
      const entry = current.get(shot.start);
      if (!entry) {
        try {
          current.set(shot.start, { activity: shotActivity.start(props), props, sent: now });
        } catch {
          // Live Activities are turned off for the app.
        }
      } else {
        entry.props = props;
        // The timer runs on its own; about one update per second keeps within iOS budgets.
        if (now - entry.sent >= 1000) {
          entry.sent = now;
          void entry.activity.update(props).catch(() => {});
        }
      }
    }
    for (const [start, { activity, props }] of current) {
      if (live.some((shot) => shot.start === start)) continue;
      current.delete(start);
      const duration = `${((now - start) / 1000).toFixed(1)} s`;
      void activity.end('default', { ...props, duration }, new Date()).catch(() => {});
    }
  }, [live, meters]);
}
