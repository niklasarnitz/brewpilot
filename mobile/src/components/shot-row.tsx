import { View } from 'react-native';
import { DoseName } from '@/components/dose-name';
import { Card } from '@/components/ui/card';
import { Chevron } from '@/components/ui/chevron';
import { Text } from '@/components/ui/text';
import { shotAmount, shotOutcome, shotTime, tenths } from '@/lib/shot-format';
import type { Shot } from '@/lib/shots';

export function ShotRow({ shot, name, twoGroups }: Readonly<{ shot: Shot; name: string; twoGroups: boolean }>) {
  return (
    <Card className="flex-row items-center gap-3 py-3">
      <View className="flex-1 gap-0.5">
        <Text variant="detail" tone="muted">{shotTime(shot, twoGroups)}</Text>
        <DoseName button={shot.button} name={name} />
        <Text variant="detail" tone={shot.outcome === 2 ? 'error' : 'muted'}>{shotOutcome(shot)}</Text>
      </View>
      <View className="items-end gap-0.5">
        <Text className="tabular-nums">{shot.incomplete ? '≥ ' : ''}{tenths(shot.duration)} s</Text>
        <Text variant="detail" tone="muted">{shotAmount(shot)}</Text>
      </View>
      <Chevron />
    </Card>
  );
}
