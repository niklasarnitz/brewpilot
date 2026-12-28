import { View } from 'react-native';
import { doseModeLabels, scaleLinks } from '@/ble/protocol';
import { Card } from '@/components/ui/card';
import { Text } from '@/components/ui/text';
import type { Session } from '@/context/machine';

export function ScaleCard({ balance, twoGroups }: Readonly<{ balance: NonNullable<Session['balance']>; twoGroups: boolean }>) {
  const lost = balance.monitorLost || balance.link === 4;
  return (
    <Card className="gap-3">
      <View className="flex-row flex-wrap items-center gap-3">
        <View className="flex-1 gap-1">
          <Text variant="detail" tone={lost ? 'error' : 'muted'}>
            Scale · {balance.monitorLost ? 'Updates unavailable' : scaleLinks[balance.link]}
            {twoGroups && !balance.monitorLost && !!balance.owner && ` · Group ${balance.owner}`}
          </Text>
          <Text>{doseModeLabels[balance.mode]}</Text>
        </View>
        {!lost && balance.link === 3 && balance.grams !== null && (
          <Text variant="title" className="font-semibold tabular-nums">
            {balance.grams.toFixed(1)} g
          </Text>
        )}
      </View>
      {balance.monitorLost ? (
        <Text variant="detail" tone="muted">
          Reconnect to the machine to see live scale updates.
        </Text>
      ) : (
        balance.mode === 1 &&
        balance.grams === null && (
          <Text variant="detail" tone="muted">
            Turn on the paired scale nearby, or pair one under Settings, Scale. Check the machine and use Continuous if you need to stop a shot.
          </Text>
        )
      )}
    </Card>
  );
}
