import { use, useEffect, useState } from 'react';
import { Alert, Pressable, ScrollView, View } from 'react-native';
import { router, Stack, useLocalSearchParams } from 'expo-router';
import { ShotChart } from '@/components/shot-chart';
import { Card } from '@/components/ui/card';
import { Text } from '@/components/ui/text';
import { MachineContext } from '@/context/machine';
import { confirmChange } from '@/lib/confirm-change';
import { pulseCount, shotAmount, shotOutcome, shotTime, shotTitle, tenths } from '@/lib/shot-format';
import { loadShots } from '@/lib/shot-store';
import { weightsOf, type Shot } from '@/lib/shots';

export default function ShotDetail() {
  const { key, archive, machineId: routeMachineId } = useLocalSearchParams<{ key: string; archive?: string; machineId?: string }>();
  const { shots, machineId, removeShot } = use(MachineContext)!;
  if (archive) return <ArchiveDetail key={JSON.stringify([archive, key])} name={archive} shotKey={key} />;
  const shot = machineId && machineId === routeMachineId ? shots.find((s) => s.key === key) : undefined;
  return <Details shot={shot} remove={removeShot} />;
}

function ArchiveDetail({ name, shotKey }: Readonly<{ name: string; shotKey: string }>) {
  const { removeLegacyShot } = use(MachineContext)!;
  const [shot, setShot] = useState<Shot | null>();
  useEffect(() => {
    let active = true;
    void loadShots(name).then(
      (shots) => { if (active) setShot(shots.find((s) => s.key === shotKey) ?? null); },
      () => { if (active) setShot(null); },
    );
    return () => { active = false; };
  }, [name, shotKey]);
  if (shot === undefined) return <Text className="p-5" tone="muted">Loading shot…</Text>;
  return <Details shot={shot ?? undefined} remove={(key) => removeLegacyShot(name, key)} />;
}

function Details({ shot, remove }: Readonly<{
  shot?: Shot; remove?: (id: string) => Promise<void>;
}>) {
  if (!shot)
    return (
      <View className="p-5">
        <Text tone="muted">This shot is no longer in the history.</Text>
      </View>
    );
  // Without weights a curve would only show pulses climbing steadily.
  const curve = shot.curve && weightsOf(shot.curve).length ? shot.curve : undefined;
  const last = curve?.at(-1);
  const incomplete = !!last && (shot.duration * 100 - last.t > 1000 ||
    curve?.some((sample, i) => {
      const previous = curve[i - 1];
      if (!previous) return sample.index === undefined ? sample.t > 0 : sample.index !== '0';
      if (sample.index === undefined || previous.index === undefined) return sample.t - previous.t > 1000;
      return BigInt(sample.index) !== BigInt(previous.index) + 1n;
    }));
  function confirmRemoval(id: string) {
    confirmChange('Delete shot?', 'This removes the shot and its curve from this phone only.', 'Delete', () => {
      void remove?.(id).then(
        () => router.back(),
        () => Alert.alert('Could not delete this shot. Please try again.'),
      );
    });
  }
  const pulseControl = shot.targetPulses ? 'Flow meter' : 'No pulse target';
  const control = shot.byWeight ? 'Weight' : pulseControl;
  const rows = shot.incomplete ? [
    ['Duration', `At least ${tenths(shot.duration)} s`],
    ['Flow meter', pulseCount(shot.pulses, 0)],
    ['Record', 'No machine summary received'],
  ] : [
    ['Duration', `${tenths(shot.duration)} s`],
    ['Amount', shotAmount(shot)],
    ['Flow meter', pulseCount(shot.pulses, shot.targetPulses)],
    ['Control', control],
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
        {curve && <ShotChart curve={curve} seconds={shot.duration / 10} target={shot.targetWeight / 10}
          final={shot.weight === null ? undefined : shot.weight / 10} />}
        {!curve && shot.byWeight ? (
          <Text variant="detail" tone="muted">
            No weight curve. The app has to be connected during the shot to record one.
          </Text>
        ) : null}
        {incomplete ? <Text variant="detail" tone="muted">Some samples are missing from this curve.</Text> : null}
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
      {remove ? (
        <Pressable accessibilityRole="button" onPress={() => confirmRemoval(shot.key)} className="self-start py-3 active:opacity-60">
          <Text tone="error">Delete from this phone</Text>
        </Pressable>
      ) : null}
    </ScrollView>
  );
}
