import { Host } from '@expo/ui';
import { Button, Text } from '@expo/ui/swift-ui';
import { buttonStyle, controlSize, disabled, frame } from '@expo/ui/swift-ui/modifiers';
import { Platform } from 'react-native';

const glass = Number.parseInt(Platform.Version as string, 10) >= 26;
const prominent = glass ? 'glassProminent' : 'borderedProminent';
const regular = glass ? 'glass' : 'bordered';

export function Action({
  label,
  run,
  primary = false,
  destructive = false,
  off = false,
}: Readonly<{
  destructive?: boolean;
  label: string;
  off?: boolean;
  primary?: boolean;
  run: () => void;
}>) {
  const variant = primary ? prominent : regular;
  return (
    <Host
      matchContents={primary ? { vertical: true } : true}
      style={primary ? { width: '100%' } : { alignSelf: 'center' }}
    >
      <Button
        modifiers={[buttonStyle(variant), controlSize(primary ? 'large' : 'regular'), disabled(off)]}
        onPress={run}
        role={destructive ? 'destructive' : undefined}
      >
        <Text modifiers={primary ? [frame({ maxWidth: 1000 })] : []}>{label}</Text>
      </Button>
    </Host>
  );
}
