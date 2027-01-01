import { View } from 'react-native';
import { CloseButton } from '@/components/ui/close-button';
import { Text } from '@/components/ui/text';

// A warning or error. It can only be closed with onDismiss.
export function Notice({ message, dismissLabel, onDismiss }: Readonly<
  ({ dismissLabel: string; onDismiss: () => void } | { dismissLabel?: undefined; onDismiss?: undefined }) & { message: string }
>) {
  if (!message) return null;
  return (
    <View accessibilityLiveRegion="polite" className="flex-row items-center gap-3">
      <Text accessibilityRole="alert" className="flex-1" selectable tone="error" variant="detail">
        {message}
      </Text>
      {onDismiss && <CloseButton label={dismissLabel} onPress={onDismiss} />}
    </View>
  );
}
