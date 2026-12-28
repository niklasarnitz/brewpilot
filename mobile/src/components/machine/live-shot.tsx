import { View } from 'react-native';
import { DoseName } from '@/components/dose-name';
import { ShotChart } from '@/components/shot-chart';
import { Card } from '@/components/ui/card';
import { Text } from '@/components/ui/text';
import { type LiveShot as Shot, weightsOf } from '@/lib/shots';

// The chart of a weighed shot. The group card shows its time and weight.
export function LiveShot({ shot, name, twoGroups, targetWeight }: Readonly<{
  name: string;
  shot: Shot;
  targetWeight?: number; // Grams.
  twoGroups: boolean;
}>) {
  if (weightsOf(shot.curve).length === 0) return null;
  return (
    <Card className="gap-3">
      <View className="flex-row flex-wrap items-center gap-2">
        {twoGroups && <Text tone="accent" variant="detail">Group {shot.group} ·</Text>}
        <DoseName button={shot.button} name={name} tone="accent" variant="detail" />
      </View>
      <ShotChart curve={shot.curve} seconds={(shot.curve.at(-1)?.t ?? 0) / 1000} target={targetWeight} />
    </Card>
  );
}
