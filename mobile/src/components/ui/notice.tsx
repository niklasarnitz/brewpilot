import { Pressable, View } from 'react-native';
import { Text } from '@/components/ui/text';

export function Notice({ message, dismissLabel, onDismiss }: Readonly<{
  message: string;
  dismissLabel: string;
  onDismiss: () => void;
}>) {
  if (!message) return null;
  return (
    <View accessibilityLiveRegion="polite" className="flex-row items-center gap-3">
      <Text selectable accessibilityRole="alert" variant="detail" tone="error" className="flex-1">
        {message}
      </Text>
      <Pressable accessibilityRole="button" accessibilityLabel={dismissLabel}
        hitSlop={12} onPress={onDismiss} className="active:opacity-60">
        <Text variant="detail" tone="accent" className="font-medium">Dismiss</Text>
      </Pressable>
    </View>
  );
}
