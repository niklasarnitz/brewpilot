import { use } from 'react';
import { Pressable, View } from 'react-native';
import { Text } from '@/components/ui/text';
import { MachineContext } from '@/context/machine';

// Shown once above the tabs, so screen readers announce it once instead of on every tab.
export function Banner() {
  const { notice, installNotice, reconnecting, dismiss } = use(MachineContext)!;
  const message = installNotice || notice;
  if (reconnecting && !installNotice)
    return (
      <View accessibilityLiveRegion="polite" className="bg-card px-4 py-2.5 ios:px-5">
        <Text variant="detail" tone="muted">
          Connection lost. Reconnecting… Showing the last known state.
        </Text>
      </View>
    );
  if (!message) return null;
  return (
    <View
      accessibilityLiveRegion="polite"
      className="flex-row items-center gap-3 bg-card px-4 py-2.5 ios:px-5"
    >
      <Text variant="detail" tone="error" className="flex-1">
        {message}
      </Text>
      <Pressable
        accessibilityRole="button"
        accessibilityLabel="Dismiss message"
        hitSlop={12}
        onPress={dismiss}
        className="active:opacity-60"
      >
        <Text variant="detail" tone="accent" className="font-medium">
          Dismiss
        </Text>
      </Pressable>
    </View>
  );
}
