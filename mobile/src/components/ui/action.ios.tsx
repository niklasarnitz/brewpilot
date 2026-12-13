import { Platform } from 'react-native';
import { Host } from '@expo/ui';
import { Button, Text } from '@expo/ui/swift-ui';
import { buttonStyle, controlSize, disabled, frame } from '@expo/ui/swift-ui/modifiers';

const glass = parseInt(Platform.Version as string, 10) >= 26;

export function Action({
  label,
  run,
  primary = false,
  off = false,
}: {
  label: string;
  run: () => void;
  primary?: boolean;
  off?: boolean;
}) {
  const variant = primary
    ? glass
      ? 'glassProminent'
      : 'borderedProminent'
    : glass
      ? 'glass'
      : 'bordered';
  return (
    <Host
      matchContents={primary ? { vertical: true } : true}
      style={primary ? { width: '100%' } : { alignSelf: 'center' }}
    >
      <Button
        onPress={run}
        modifiers={[buttonStyle(variant), controlSize(primary ? 'large' : 'regular'), disabled(off)]}
      >
        <Text modifiers={primary ? [frame({ maxWidth: 1000 })] : []}>{label}</Text>
      </Button>
    </Host>
  );
}
