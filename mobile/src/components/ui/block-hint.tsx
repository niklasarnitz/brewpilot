import { Text } from '@/components/ui/text';

// Why the buttons of a page are off now, see writeBlock.
export function BlockHint({ reason }: Readonly<{ reason?: string }>) {
  if (!reason) return null;
  return <Text variant="detail" tone="muted" accessibilityLiveRegion="polite" className="text-center">{reason}</Text>;
}
