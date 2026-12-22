import { use } from 'react';
import { View } from 'react-native';
import { Notice } from '@/components/ui/notice';
import { Text } from '@/components/ui/text';
import { MachineContext } from '@/context/machine';

// Shown once above the tabs, so screen readers announce it once instead of on every tab.
export function Banner() {
  const { notice, installNotice, reconnecting, dismissNotice, dismissInstallNotice } = use(MachineContext)!;
  if (!reconnecting && !notice && !installNotice) return null;
  return (
    <View className="gap-2 bg-card px-4 py-2.5 ios:px-5">
      {reconnecting ? (
        <Text accessibilityLiveRegion="polite" variant="detail" tone="muted">
          Connection lost. Reconnecting… Showing the last known state.
        </Text>
      ) : <Notice message={notice} dismissLabel="Dismiss machine message" onDismiss={dismissNotice} />}
      <Notice message={installNotice} dismissLabel="Dismiss firmware update result" onDismiss={dismissInstallNotice} />
    </View>
  );
}
