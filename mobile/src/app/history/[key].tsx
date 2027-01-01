import { use, useCallback, useEffect, useState } from 'react';
import { Alert, ScrollView, View } from 'react-native';
import { router, Stack, useLocalSearchParams } from 'expo-router';
import { hasTwoGroups } from '@/ble/protocol';
import { ShotResult } from '@/components/shot-result';
import { Action } from '@/components/ui/action';
import { Card } from '@/components/ui/card';
import { Row, Rows } from '@/components/ui/row';
import { Text } from '@/components/ui/text';
import { MachineContext } from '@/context/machine';
import { confirmChange } from '@/lib/confirm-change';
import { doseName } from '@/lib/doses';
import { shotDetails, shotTime } from '@/lib/shot-format';
import { weightsOf, type Sample, type Shot } from '@/lib/shots';

type Read = { shot: Shot; curve?: Sample[]; status: 'loading' | 'loaded' | 'failed' };

export default function ShotDetail() {
  const { key, machineId: routeMachineId } = useLocalSearchParams<{ key: string; machineId?: string }>();
  const { shots, machineId } = use(MachineContext)!;
  const shot = machineId && machineId === routeMachineId ? shots.find((s) => s.key === key) : undefined;
  if (shot) return <Details key={key} shot={shot} />;
  return (
    <View className="p-5">
      <Text tone="muted">This shot is no longer in the history.</Text>
    </View>
  );
}

// The list has no curves. A changed shot is a new object, so a curve that is still growing is read again.
// Until then the shot stays as it was, because a new duration with the old curve would look like missing samples.
function useCurve(shot: Shot) {
  const { readShotCurve } = use(MachineContext)!;
  const [state, setState] = useState<Read>({ shot, status: 'loading' });
  useEffect(() => {
    let active = true;
    readShotCurve(shot.key).then(
      (curve) => { if (active) setState({ shot, curve, status: 'loaded' }); },
      () => { if (active) setState((old) => ({ ...(old.curve ? old : { shot }), status: 'failed' })); },
    );
    return () => { active = false; };
  }, [shot, readShotCurve]);
  return state;
}

function curveHint({ shot, curve, status }: Read) {
  if (status === 'failed') return 'Could not load the curve. Open the shot again to retry.';
  if (!shot.byWeight || (curve && weightsOf(curve).length)) return '';
  if (status === 'loading') return 'Loading curve…';
  return 'No weight curve. The app has to be connected during the shot to record one.';
}

function Details({ shot: latest }: Readonly<{ shot: Shot }>) {
  const { settings, snapshot, removeShot } = use(MachineContext)!;
  const read = useCurve(latest);
  const { shot, curve, status } = read;
  const hint = curveHint(read);
  const remove = useCallback(() => {
    confirmChange('Delete shot?', 'This removes the shot and its curve from this phone only.', 'Delete', () => {
      void removeShot?.(shot.key).then(
        () => router.back(),
        () => Alert.alert('Could not delete this shot. Please try again.'),
      );
    });
  }, [removeShot, shot.key]);
  return (
    <ScrollView
      contentInsetAdjustmentBehavior="automatic"
      contentContainerClassName="gap-4 px-4 py-4 ios:px-5"
    >
      <Stack.Screen options={{ title: shotTime(shot, hasTwoGroups(snapshot)) }} />
      <ShotResult shot={shot} name={doseName(settings, shot.button)} curve={curve}>
        {!!hint && <Text variant="detail" tone={status === 'failed' ? 'error' : 'muted'}>{hint}</Text>}
      </ShotResult>
      <Card className="py-2.5">
        <Rows>
          {shotDetails(shot).map(([label, value]) => <Row key={label} label={label} value={value} />)}
        </Rows>
      </Card>
      {removeShot ? <Action destructive label="Delete from this phone" run={remove} /> : null}
    </ScrollView>
  );
}
