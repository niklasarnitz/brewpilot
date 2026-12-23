import { useEffect, useState } from 'react';
import { View } from 'react-native';
import { buttons } from '@/ble/protocol';
import { ShotChart } from '@/components/shot-chart';
import { Card } from '@/components/ui/card';
import { Text } from '@/components/ui/text';
import { pulseCount } from '@/lib/shot-format';
import { weightsOf, type LiveShot as Shot } from '@/lib/shots';

export function LiveShot({ shot, meters, doseName, targetWeight }: Readonly<{
  shot: Shot;
  meters: boolean;
  doseName?: string;
  targetWeight?: number; // Grams.
}>) {
  const [now, setNow] = useState(Date.now);
  useEffect(() => {
    const timer = setInterval(() => setNow(Date.now()), 100);
    return () => clearInterval(timer);
  }, []);
  const seconds = Math.max(0, now - shot.start) / 1000;
  // Only weighed shots have a weight and a chart. The others show their pulses.
  const weighed = weightsOf(shot.curve).length > 0;
  const pulses = meters ? pulseCount(shot.pulses, shot.target) : '';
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
          {weighed ? (
            <>
              <Text variant="detail" tone="muted">{pulses || 'Weight'}</Text>
              <Text variant="display" className="tabular-nums">
                {shot.grams === null ? '– g' : `${shot.grams.toFixed(1)} g`}
              </Text>
            </>
          ) : !!pulses && <Text variant="headline" className="tabular-nums">{pulses}</Text>}
        </View>
      </View>
      {weighed && <ShotChart curve={shot.curve} seconds={seconds} target={targetWeight} />}
    </Card>
  );
}
