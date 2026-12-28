import { use } from 'react';
import { Alert, ScrollView, View } from 'react-native';
import { router, Stack, useLocalSearchParams } from 'expo-router';
import { hasTwoGroups } from '@/ble/protocol';
import { DoseName } from '@/components/dose-name';
import { ShotChart } from '@/components/shot-chart';
import { Action } from '@/components/ui/action';
import { Card } from '@/components/ui/card';
import { Row, Rows } from '@/components/ui/row';
import { Text } from '@/components/ui/text';
import { MachineContext } from '@/context/machine';
import { confirmChange } from '@/lib/confirm-change';
import { doseName } from '@/lib/doses';
import { pulseCount, shotAmount, shotOutcome, shotTime, tenths } from '@/lib/shot-format';
import { weightsOf, type Shot } from '@/lib/shots';

export default function ShotDetail() {
  const { key, machineId: routeMachineId } = useLocalSearchParams<{ key: string; machineId?: string }>();
  const { shots, machineId, removeShot, settings, snapshot } = use(MachineContext)!;
  const shot = machineId && machineId === routeMachineId ? shots.find((s) => s.key === key) : undefined;
  return <Details shot={shot} name={doseName(settings, shot?.button ?? -1)} twoGroups={hasTwoGroups(snapshot)} remove={removeShot} />;
}

function Details({ shot, name, twoGroups, remove }: Readonly<{
  shot?: Shot; name: string; twoGroups: boolean; remove?: (id: string) => Promise<void>;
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
      <Stack.Screen options={{ title: shotTime(shot, twoGroups) }} />
      <Card className="gap-3">
        <DoseName button={shot.button} name={name} variant="headline" />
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
        <Rows>
          {rows.map(([label, value]) => <Row key={label} label={label} value={value} />)}
        </Rows>
      </Card>
      {remove ? (
        <Action destructive label="Delete from this phone" run={() => confirmRemoval(shot.key)} />
      ) : null}
    </ScrollView>
  );
}
