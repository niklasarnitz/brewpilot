import { Platform, View } from 'react-native';
import { Host, Icon } from '@expo/ui';
import { Card } from '@/components/ui/card';
import { Text } from '@/components/ui/text';
import { shotAmount, shotOutcome, shotTime, tenths } from '@/lib/shot-format';
import type { Shot } from '@/lib/shots';
import { useColors } from '@/theme/colors';

export function ShotRow({ shot, title }: Readonly<{ shot: Shot; title: string }>) {
  const c = useColors();
  return (
    <Card className="flex-row items-center gap-3 py-3">
      <View className="flex-1 gap-0.5">
        <Text variant="detail" tone="muted">{shotTime(shot)}</Text>
        <Text>{title}</Text>
        <Text variant="detail" tone={shot.outcome === 2 ? 'error' : 'muted'}>{shotOutcome(shot)}</Text>
      </View>
      <View className="items-end gap-0.5">
        <Text className="tabular-nums">{shot.incomplete ? '≥ ' : ''}{tenths(shot.duration)} s</Text>
        <Text variant="detail" tone="muted">{shotAmount(shot)}</Text>
      </View>
      {Platform.OS === 'ios' && (
        <Host matchContents>
          <Icon name="chevron.right" size={13} color={c.muted} />
        </Host>
      )}
    </Card>
  );
}
