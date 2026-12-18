import type { LiveActivityFactory } from 'expo-widgets';

// Live Activities exist only on iOS (shot-activity.ios.tsx); other platforms show the in-app view.
export type ShotActivityProps = {
  group: number;
  start: number;
  weight: string;
  detail: string;
  duration?: string;
};

export const shotActivity: LiveActivityFactory<ShotActivityProps> | null = null;
