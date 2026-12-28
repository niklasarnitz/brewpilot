import { Button, Host, Text as Label } from '@expo/ui';
import { useColors } from '@/theme/colors';

export function Action({
  label,
  run,
  primary = false,
  destructive = false,
  off = false,
}: Readonly<{
  label: string;
  run: () => void;
  primary?: boolean;
  destructive?: boolean;
  off?: boolean;
}>) {
  const { error } = useColors();
  return (
    <Host
      matchContents={primary ? { vertical: true } : true}
      style={primary ? { width: '100%' } : { alignSelf: 'center' }}
    >
      <Button
        variant={primary ? 'filled' : 'text'}
        label={label}
        onPress={run}
        disabled={off}
        style={primary ? { width: '100%', height: 56 } : undefined}
      >
        {/* Without children the button shows its label. Its own color dims it while disabled. */}
        {destructive && !off ? <Label textStyle={{ color: error }}>{label}</Label> : undefined}
      </Button>
    </Host>
  );
}
