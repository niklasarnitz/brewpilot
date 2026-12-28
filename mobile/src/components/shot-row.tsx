import { memo } from 'react';
import { Pressable, View } from 'react-native';
import { Link } from 'expo-router';
import { DoseName } from '@/components/dose-name';
import { Card } from '@/components/ui/card';
import { Chevron } from '@/components/ui/chevron';
import { Text } from '@/components/ui/text';
import { formatCount, tenths } from '@/lib/format';
import { shotAmount, shotOutcome } from '@/lib/shot-format';
import type { Shot } from '@/lib/shots';

// One shot of the list, then how many are missing before it. Memoized, because the page renders with every status.
// So everything that can change is a property, also the time: "Today" ends at midnight.
export const ShotRow = memo(function ShotRow({ shot, name, time, machineId, missing }: Readonly<{
  shot: Shot; name: string; time: string; machineId?: string; missing: number;
}>) {
  const gap = `${formatCount(missing)} ${missing === 1 ? 'shot' : 'shots'} missing`;
  return (
    <View className="gap-3">
      <Link href={{ pathname: '/history/[key]', params: { key: shot.key, machineId } }} asChild>
        <Pressable accessibilityRole="link" className="active:opacity-60">
          <Card className="flex-row items-center gap-3 py-3">
            <View className="flex-1 gap-0.5">
              <Text variant="detail" tone="muted">{time}</Text>
              <DoseName button={shot.button} name={name} />
              <Text variant="detail" tone={shot.outcome === 2 ? 'error' : 'muted'}>{shotOutcome(shot)}</Text>
            </View>
            <View className="items-end gap-0.5">
              <Text className="tabular-nums">{shot.incomplete ? '≥ ' : ''}{tenths(shot.duration)} s</Text>
              <Text variant="detail" tone="muted">{shotAmount(shot)}</Text>
            </View>
            <Chevron />
          </Card>
        </Pressable>
      </Link>
      {missing > 0 && (
        <Text variant="detail" tone="muted" accessibilityLabel={gap} className="text-center">— {gap} —</Text>
      )}
    </View>
  );
});
