import { Button, Host, Text as Label } from '@expo/ui';
import { useColors } from '@/theme/colors';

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
  const { error } = useColors();
  return (
    <Host
      matchContents={primary ? { vertical: true } : true}
      style={primary ? { width: '100%' } : { alignSelf: 'center' }}
    >
      <Button
        disabled={off}
        label={label}
        onPress={run}
        style={primary ? { width: '100%', height: 56 } : undefined}
        variant={primary ? 'filled' : 'text'}
      >
        {/* Without children the button shows its label. Its own color dims it while disabled. */}
        {destructive && !off ? <Label textStyle={{ color: error }}>{label}</Label> : undefined}
      </Button>
    </Host>
  );
}
