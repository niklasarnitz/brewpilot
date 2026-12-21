import { View } from 'react-native';
import { scaleLinks } from '@/ble/protocol';
import { Card } from '@/components/ui/card';
import { Text } from '@/components/ui/text';
import type { Session } from '@/context/machine';

// The scale's link and weight on the screens that run a weighed session. last is the weight
// to keep showing once the machine has let go of the scale after a session.
export function ScaleStatus({
  balance,
  starting = false,
  last,
}: Readonly<{ balance: Session['balance']; starting?: boolean; last?: number | null }>) {
  const unavailable = !balance || balance.monitorLost;
  const disconnected = !unavailable && balance.link === 0 && last != null;
  let label = 'Updates unavailable';
  let grams: number | null = null;
  if (!unavailable) {
    label = starting ? 'Starting…' : scaleLinks[balance.link];
    if (balance.link === 3) grams = balance.grams;
  }
  if (disconnected) {
    label = 'Disconnected';
    grams = last;
  }
  return (
    <Card className="flex-row flex-wrap items-center gap-3">
      <View className="flex-1 gap-1">
        <Text variant="detail" tone={balance?.link === 4 ? 'error' : 'muted'}>
          Scale
        </Text>
        <Text>
          {label}
        </Text>
      </View>
      {grams != null && (
        <Text variant="title" className="font-semibold tabular-nums" tone={disconnected ? 'muted' : 'text'}>
          {grams.toFixed(1)} g
        </Text>
      )}
    </Card>
  );
}
