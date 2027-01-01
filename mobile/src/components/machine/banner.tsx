import { Pressable, View } from 'react-native';
import { Notice } from '@/components/ui/notice';
import { Text } from '@/components/ui/text';
import { VStack } from '@/components/ui/vstack';
import { useSession } from '@/context/machine';

// Shown once above the tabs, so screen readers announce it once instead of on every tab.
export function Banner() {
  const { notice, installNotice, reconnecting, offline, retry, dismissNotice, dismissInstallNotice } = useSession();
  if (!reconnecting && !notice && !installNotice) return null;
  return (
    <VStack className="bg-card px-4 py-2.5 ios:px-5" spacing={2}>
      {!!offline && (
        <View className="flex-row items-center gap-3">
          <View className="flex-1"><Notice message={`${offline} Showing the last known state.`} /></View>
          <Pressable accessibilityRole="button" className="active:opacity-60" hitSlop={12} onPress={retry}>
            <Text tone="accent">Retry</Text>
          </Pressable>
        </View>
      )}
      {!offline && reconnecting && (
        <Text accessibilityLiveRegion="polite" tone="muted" variant="detail">
          Connection lost. Reconnecting… Showing the last known state.
        </Text>
      )}
      {!reconnecting && <Notice dismissLabel="Dismiss machine message" message={notice} onDismiss={dismissNotice} />}
      <Notice dismissLabel="Dismiss firmware update result" message={installNotice} onDismiss={dismissInstallNotice} />
    </VStack>
  );
}
