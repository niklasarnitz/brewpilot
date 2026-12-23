import { useCallback } from 'react';
import { Pressable, View } from 'react-native';
import { buttons } from '@/ble/protocol';
import { ShotChart } from '@/components/shot-chart';
import { Card } from '@/components/ui/card';
import { Text } from '@/components/ui/text';
import { weightsOf, type FinishedShot as Finished, type Shot } from '@/lib/shots';

// The machine's summary arrives once the weight has settled. Until then the scale's last reading stands in.
export function FinishedShot({ shot, record, doseName, targetWeight, close }: Readonly<{
  shot: Finished;
  record?: Shot;
  doseName?: string;
  targetWeight: number; // Grams.
  close: (key: string) => void;
}>) {
  const summary = record?.incomplete ? undefined : record;
  const target = summary ? summary.targetWeight / 10 : targetWeight;
  const final = summary?.weight == null ? weightsOf(shot.curve).at(-1)?.v : summary.weight / 10;
  const onClose = useCallback(() => close(shot.key), [close, shot.key]);
  return (
    <Card className="gap-3">
      <View className="flex-row items-center justify-between gap-3">
        <Text variant="detail" tone="muted" className="flex-1">
          Last shot · Group {shot.group} · {doseName || buttons[shot.button] || 'Shot'}
        </Text>
        <Pressable accessibilityRole="button" accessibilityLabel="Close chart" onPress={onClose} hitSlop={12}
          className="px-2 active:opacity-60">
          <Text variant="headline" tone="muted">✕</Text>
        </Pressable>
      </View>
      <View className="flex-row flex-wrap items-end justify-between gap-3">
        <Text variant="display" className="tabular-nums">{shot.seconds.toFixed(1)} s</Text>
        <View className="items-end gap-1">
          {!!target && <Text variant="detail" tone="muted">Target {target.toFixed(1)} g</Text>}
          {final !== undefined && <Text variant="display" className="tabular-nums">{final.toFixed(1)} g</Text>}
        </View>
      </View>
      <ShotChart curve={shot.curve} seconds={shot.seconds} target={target} final={final} />
    </Card>
  );
}
