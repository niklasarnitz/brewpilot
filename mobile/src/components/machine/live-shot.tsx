import { View } from 'react-native';
import { DoseName } from '@/components/dose-name';
import { ShotChart } from '@/components/shot-chart';
import { Card } from '@/components/ui/card';
import { Text } from '@/components/ui/text';
import { weightsOf, type LiveShot as Shot } from '@/lib/shots';

// The chart of a weighed shot. The group card shows the time and pulses of every shot.
export function LiveShot({ shot, name, twoGroups, targetWeight }: Readonly<{
  shot: Shot;
  name: string;
  twoGroups: boolean;
  targetWeight?: number; // Grams.
}>) {
  if (!weightsOf(shot.curve).length) return null;
  return (
    <Card className="gap-3">
      <View className="flex-row flex-wrap items-end justify-between gap-3">
        <View className="shrink flex-row flex-wrap items-center gap-2">
          {twoGroups && <Text variant="detail" tone="accent">Group {shot.group} ·</Text>}
          <DoseName button={shot.button} name={name} variant="detail" tone="accent" />
        </View>
        <Text variant="display" className="tabular-nums">
          {shot.grams === null ? '– g' : `${shot.grams.toFixed(1)} g`}
        </Text>
      </View>
      <ShotChart curve={shot.curve} seconds={(shot.curve.at(-1)?.t ?? 0) / 1000} target={targetWeight} />
    </Card>
  );
}
