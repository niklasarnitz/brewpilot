import { View } from 'react-native';
import { buttons } from '@/ble/protocol';
import { ShotChart } from '@/components/shot-chart';
import { Card } from '@/components/ui/card';
import { Text } from '@/components/ui/text';
import { weightsOf, type LiveShot as Shot } from '@/lib/shots';

// The chart of a weighed pull. The group card shows the time and pulses of every pull.
export function LiveShot({ shot, doseName, targetWeight }: Readonly<{
  shot: Shot;
  doseName?: string;
  targetWeight?: number; // Grams.
}>) {
  if (!weightsOf(shot.curve).length) return null;
  return (
    <Card className="gap-3">
      <View className="flex-row flex-wrap items-end justify-between gap-3">
        <Text variant="detail" tone="accent">
          Group {shot.group} · {doseName || buttons[shot.button]}
        </Text>
        <Text variant="display" className="tabular-nums">
          {shot.grams === null ? '– g' : `${shot.grams.toFixed(1)} g`}
        </Text>
      </View>
      <ShotChart curve={shot.curve} seconds={(shot.curve.at(-1)?.t ?? 0) / 1000} target={targetWeight} />
    </Card>
  );
}
