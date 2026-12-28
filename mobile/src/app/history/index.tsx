import { use, useCallback } from 'react';
import { FlatList, type ListRenderItem, View } from 'react-native';
import { hasTwoGroups } from '@/ble/protocol';
import { TabHeader } from '@/components/machine/tab-header';
import { ShotRow } from '@/components/shot-row';
import { Card } from '@/components/ui/card';
import { Text } from '@/components/ui/text';
import { MachineContext } from '@/context/machine';
import { doseName } from '@/lib/doses';
import { shotTime } from '@/lib/shot-format';
import type { Shot } from '@/lib/shots';

const keyOf = (shot: Shot) => shot.key;

export default function History() {
  const { shots, missingShots, machineId, historyIssue, settings, snapshot } = use(MachineContext)!;
  const twoGroups = hasTwoGroups(snapshot);
  const today = new Date().toDateString();
  const renderShot = useCallback<ListRenderItem<Shot>>(({ item }) => (
    <ShotRow machineId={machineId} missing={missingShots.get(item.key) ?? 0} name={doseName(settings, item.button)}
      shot={item} time={shotTime(item, twoGroups, new Date(today))} />
  ), [settings, twoGroups, today, machineId, missingShots]);
  return (
    <FlatList
      className="bg-page"
      contentContainerClassName="gap-3 px-4 pb-5 ios:px-5"
      contentInsetAdjustmentBehavior="automatic"
      data={shots}
      keyExtractor={keyOf}
      ListEmptyComponent={(
        <Card className="gap-2">
          <Text className="font-medium">No shots yet</Text>
          <Text tone="muted" variant="detail">
            Shots of at least 5 seconds appear here. This phone keeps synced shots, including any
            samples it received, after they roll off the machine’s last 20.
          </Text>
        </Card>
      )}
      ListHeaderComponent={(
        <View className="gap-3">
          <TabHeader title="Shot history" />
          {historyIssue ? <Text accessibilityRole="alert" tone="muted">{historyIssue}</Text> : null}
        </View>
      )}
      renderItem={renderShot}
    />
  );
}
