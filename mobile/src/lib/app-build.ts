import { expo } from '../../app.json';

// The Android APK workflow sets EXPO_PUBLIC_BUILD_COMMIT; Expo inlines it when it bundles.
// Local and dev builds have none, so they say so instead of showing a stale commit.
const build: string | undefined = process.env.EXPO_PUBLIC_BUILD_COMMIT;
const commit = build?.slice(0, 7);

export const appBuild = `${expo.version} (${commit || 'local build'})`;
