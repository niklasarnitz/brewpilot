import { Pressable } from 'react-native';
import { Text } from '@/components/ui/text';

export function CloseButton({ label, onPress }: Readonly<{ label: string; onPress: () => void }>) {
  return (
    <Pressable accessibilityLabel={label} accessibilityRole="button" className="px-2 active:opacity-60" hitSlop={12}
      onPress={onPress}>
      <Text tone="muted" variant="headline">✕</Text>
    </Pressable>
  );
}
