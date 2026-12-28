import { useEffect, useRef } from 'react';
import type { LiveActivity } from 'expo-widgets';
import { buttons } from '@/ble/protocol';
import { shotActivity, type ShotActivityProps } from '@/lib/shot-activity';
import { pulseCount } from '@/lib/shot-format';
import type { LiveShot } from '@/lib/shots';

// Without a status notification for this long, iOS marks the activity stale.
const staleAfterMs = 5000;

type Running = { activity: LiveActivity<ShotActivityProps>; props: ShotActivityProps; sent: number };

function propsOf(shot: LiveShot, meters: boolean, twoGroups: boolean): ShotActivityProps {
  return {
    title: twoGroups ? `Group ${shot.group}` : 'Shot',
    start: shot.start,
    weight: shot.grams === null ? '– g' : `${shot.grams.toFixed(1)} g`,
    detail: meters ? pulseCount(shot.pulses, shot.target) : buttons[shot.button],
  };
}

// One Live Activity per running shot (iOS), kept by group: both groups can start in one frame.
// Updates arrive only while iOS keeps the app's Bluetooth connection alive, which the
// bluetooth-central background mode allows when locked. A lost connection ends the activities
// at once, without a duration: nobody knows how the shot ended. uptime is the machine's, in
// seconds: it refreshes the activities while the shot itself does not change.
export function useShotActivity(
  live: LiveShot[],
  meters: boolean,
  twoGroups: boolean,
  connected: boolean,
  uptime: number | undefined,
) {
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
    for (const [group, { activity, props }] of current) {
      if (live.some((shot) => shot.group === group && shot.start === props.start)) continue;
      current.delete(group);
      if (!connected) {
        void activity.end('immediate').catch(() => {});
        continue;
      }
      const duration = `${((now - props.start) / 1000).toFixed(1)} s`;
      void activity.end('default', { ...props, duration }, new Date()).catch(() => {});
    }
    const stale = new Date(now + staleAfterMs);
    for (const shot of live) {
      const props = propsOf(shot, meters, twoGroups);
      const entry = current.get(shot.group);
      if (!entry) {
        try {
          current.set(shot.group, { activity: shotActivity.start(props, undefined, stale), props, sent: now });
        } catch {
          // Live Activities are turned off for the app.
        }
      } else {
        entry.props = props;
        // The timer runs on its own; about one update per second keeps within iOS budgets.
        if (now - entry.sent >= 1000) {
          entry.sent = now;
          void entry.activity.update(props, stale).catch(() => {});
        }
      }
    }
  }, [live, meters, twoGroups, connected, uptime]);
}
