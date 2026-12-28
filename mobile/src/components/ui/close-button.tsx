import { Pressable } from 'react-native';
import { Text } from '@/components/ui/text';

export function CloseButton({ label, onPress }: Readonly<{ label: string; onPress: () => void }>) {
  return (
    <Pressable accessibilityRole="button" accessibilityLabel={label} onPress={onPress} hitSlop={12}
      className="px-2 active:opacity-60">
      <Text variant="headline" tone="muted">✕</Text>
    </Pressable>
  );
}
