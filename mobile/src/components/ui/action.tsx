import { Button, Host } from '@expo/ui';

export function Action({
  label,
  run,
  primary = false,
  off = false,
}: Readonly<{
  label: string;
  run: () => void;
  primary?: boolean;
  off?: boolean;
}>) {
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
      />
    </Host>
  );
}
