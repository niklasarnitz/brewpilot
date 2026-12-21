import { View } from 'react-native';
import { scaleLinks } from '@/ble/protocol';
import { Card } from '@/components/ui/card';
import { Text } from '@/components/ui/text';
import type { Session } from '@/context/machine';

// The scale's link and weight on the screens that run a weighed session.
export function ScaleStatus({
  balance,
  starting = false,
}: Readonly<{ balance: Session['balance']; starting?: boolean }>) {
  const unavailable = !balance || balance.monitorLost;
  return (
    <Card className="flex-row flex-wrap items-center gap-3">
      <View className="flex-1 gap-1">
        <Text variant="detail" tone={balance?.link === 4 ? 'error' : 'muted'}>
          Scale
        </Text>
        <Text>
          {unavailable ? 'Updates unavailable' : starting ? 'Starting…' : scaleLinks[balance.link]}
        </Text>
      </View>
      {!unavailable && balance.link === 3 && balance.grams != null && (
        <Text variant="title" className="font-semibold tabular-nums">
          {balance.grams.toFixed(1)} g
        </Text>
      )}
    </Card>
  );
}
