import { useEffect, useState } from 'react';
import { View } from 'react-native';
import { buttons } from '@/ble/protocol';
import { ShotChart } from '@/components/shot-chart';
import { Card } from '@/components/ui/card';
import { Text } from '@/components/ui/text';
import { pulseCount } from '@/lib/shot-format';
import type { LiveShot as Shot } from '@/lib/shot-recorder';

export function LiveShot({ shot, meters, doseName }: Readonly<{ shot: Shot; meters: boolean; doseName?: string }>) {
  const [now, setNow] = useState(Date.now);
  useEffect(() => {
    const timer = setInterval(() => setNow(Date.now()), 100);
    return () => clearInterval(timer);
  }, []);
  const seconds = Math.max(0, now - shot.start) / 1000;
  return (
    <Card className="gap-3">
      <View className="flex-row flex-wrap items-end justify-between gap-3">
        <View className="gap-1">
          <Text variant="detail" tone="accent">
            Group {shot.group} · {doseName || buttons[shot.button]}
            {shot.programming ? ' · Programming' : ''}
          </Text>
          <Text
            accessibilityLabel={`${Math.floor(seconds)} seconds`}
            variant="hero"
            className="tabular-nums"
          >
            {seconds.toFixed(1)} s
          </Text>
        </View>
        <View className="items-end gap-1">
          <Text variant="detail" tone="muted">
            {meters ? pulseCount(shot.pulses, shot.target) : 'Weight'}
          </Text>
          <Text variant="display" className="tabular-nums">
            {shot.grams === null ? '– g' : `${shot.grams.toFixed(1)} g`}
          </Text>
        </View>
      </View>
      {shot.curve.some((s) => s.grams !== null) ? (
        <ShotChart curve={shot.curve} seconds={seconds} />
      ) : (
        <Text variant="detail" tone="muted">
          Connect a Bluetooth scale to the machine to see the weight curve.
        </Text>
      )}
    </Card>
  );
}
