import type { LiveActivityFactory } from 'expo-widgets';

import type { ShotActivityProps } from '@/lib/shot-activity.ios';

// Live Activities exist only on iOS (shot-activity.ios.tsx); other platforms show the in-app view.
export type { ShotActivityProps };

export const shotActivity: LiveActivityFactory<ShotActivityProps> | null = null;
