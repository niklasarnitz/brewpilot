import { Text } from '@/components/ui/text';

// Why the buttons of a page are off now, see writeBlock.
export function BlockHint({ reason }: Readonly<{ reason?: string }>) {
  if (!reason) return null;
  return <Text accessibilityLiveRegion="polite" className="text-center" tone="muted" variant="detail">{reason}</Text>;
}
