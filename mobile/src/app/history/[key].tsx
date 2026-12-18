import { use } from 'react';
import { ScrollView, View } from 'react-native';
import { Stack, useLocalSearchParams } from 'expo-router';
import { ShotChart } from '@/components/shot-chart';
import { Card } from '@/components/ui/card';
import { Text } from '@/components/ui/text';
import { MachineContext } from '@/context/machine';
import { shotAmount, shotOutcome, shotTime, shotTitle, tenths } from '@/lib/shot-format';

export default function ShotDetail() {
  const { key } = useLocalSearchParams<{ key: string }>();
  const { shots } = use(MachineContext)!;
  const shot = shots.find((s) => s.key === key);
  if (!shot)
    return (
      <View className="p-5">
        <Text tone="muted">This shot is no longer in the history.</Text>
      </View>
    );
  const rows = [
    ['Duration', `${tenths(shot.duration)} s`],
    ['Amount', shotAmount(shot)],
    ['Pulses', `${shot.pulses}${shot.targetPulses ? ` / ${shot.targetPulses}` : ''}`],
    ['Control', shot.byWeight ? 'Weight' : 'Flow meter'],
    ['Post-stop correction', shot.correction ? `${tenths(shot.correction)} g` : 'None'],
    ['Result', shotOutcome(shot)],
    ['Record', shot.seq === null ? 'Not on the machine yet' : `#${shot.seq} · power-on ${shot.boot}`],
  ];
  return (
    <ScrollView
      contentInsetAdjustmentBehavior="automatic"
      contentContainerClassName="gap-4 px-4 py-4 ios:px-5"
    >
      <Stack.Screen options={{ title: shotTime(shot) }} />
      <Card className="gap-3">
        <Text variant="headline">{shotTitle(shot)}</Text>
        {shot.curve ? (
          <ShotChart curve={shot.curve} seconds={shot.duration / 10} />
        ) : (
          <Text variant="detail" tone="muted">
            No weight curve: the app was not watching this shot with a scale connected.
          </Text>
        )}
      </Card>
      <Card className="py-0.5">
        {rows.map(([label, value], i) => (
          <View
            key={label}
            className={`min-h-12 flex-row items-center gap-3 border-line py-2 ${i ? 'ios:border-t-hairline' : ''}`}
          >
            <Text className="flex-1">{label}</Text>
            <Text tone="muted" className="shrink text-right">
              {value}
            </Text>
          </View>
        ))}
      </Card>
    </ScrollView>
  );
}
