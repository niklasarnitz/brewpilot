import { useCallback, useEffect, useState } from 'react';
import { Alert, AppState, Linking, View } from 'react-native';
import { checkAndroidUpdate } from '@/ble/firmware';
import { Action } from '@/components/ui/action';
import { Text } from '@/components/ui/text';
import { expo } from '../../app.json';

type Update = NonNullable<Awaited<ReturnType<typeof checkAndroidUpdate>>>;

export function AppUpdate({ hidden }: Readonly<{ hidden: boolean }>) {
  const [update, setUpdate] = useState<Update>();
  const [dismissed, setDismissed] = useState<string>();
  useEffect(() => {
    let nextCheck = 0;
    let controller: AbortController;
    async function check() {
      if (Date.now() < nextCheck) return;
      nextCheck = Date.now() + 60 * 60 * 1000;
      controller = new AbortController();
      const { signal } = controller;
      const timer = setTimeout(() => controller.abort(), 15_000);
      try {
        const available = await checkAndroidUpdate(expo.version, signal);
        if (!signal.aborted) setUpdate(available);
      } catch {
        // Offline use must not interrupt machine controls. Retry on a later foreground.
        nextCheck = Date.now() + 60_000;
      } finally {
        clearTimeout(timer);
      }
    }
    void check();
    const subscription = AppState.addEventListener('change', (state) => {
      if (state === 'active') void check();
    });
    return () => {
      controller.abort();
      subscription.remove();
    };
  }, []);

  if (hidden || !update || dismissed === update.version) return null;
  return <Available dismiss={setDismissed} update={update} />;
}

function Available({ update: { version, url }, dismiss }: Readonly<{ dismiss: (version: string) => void; update: Update }>) {
  const later = useCallback(() => dismiss(version), [dismiss, version]);
  const download = useCallback(() => {
    void Linking.openURL(url).catch(() =>
      Alert.alert('Could not open GitHub', 'Open the BrewPilot release in your browser.'),
    );
  }, [url]);
  return (
    <View accessibilityLiveRegion="polite" className="flex-row items-center bg-card pl-4 pr-1">
      <Text className="flex-1" variant="detail">BrewPilot {version} available</Text>
      <Action label="Later" run={later} />
      <Action label="Download APK" run={download} />
    </View>
  );
}
