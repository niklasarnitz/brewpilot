import { useCallback } from 'react';
import type { ListRenderItem } from 'react-native';
import { hasTwoGroups } from '@/ble/protocol';
import { TabHeader } from '@/components/machine/tab-header';
import { ShotRow } from '@/components/shot-row';
import { Card } from '@/components/ui/card';
import { List } from '@/components/ui/list';
import { Text } from '@/components/ui/text';
import { VStack } from '@/components/ui/vstack';
import { useSession } from '@/context/machine';
import { doseName } from '@/lib/doses';
import { shotTime } from '@/lib/shot-format';
import type { Shot } from '@/lib/shots';

const keyOf = (shot: Shot) => shot.key;

export default function History() {
  const { shots, missingShots, machineId, historyIssue, settings, snapshot } = useSession();
  const twoGroups = hasTwoGroups(snapshot);
  const today = new Date().toDateString();
  const renderShot = useCallback<ListRenderItem<Shot>>(({ item }) => (
    <ShotRow machineId={machineId} missing={missingShots.get(item.key) ?? 0} name={doseName(settings, item.button)}
      shot={item} time={shotTime(item, twoGroups, new Date(today))} />
  ), [settings, twoGroups, today, machineId, missingShots]);
  return (
    <List
      data={shots}
      keyExtractor={keyOf}
      kind="page"
      ListEmptyComponent={(
        <Card spacing={2}>
          <Text className="font-medium">No shots yet</Text>
          <Text tone="muted" variant="detail">
            Shots of at least 5 seconds appear here. This phone keeps synced shots, including any
            samples it received, after they roll off the machine’s last 20.
          </Text>
        </Card>
      )}
      ListHeaderComponent={(
        <VStack>
          <TabHeader title="Shot history" />
          {historyIssue ? <Text accessibilityRole="alert" tone="muted">{historyIssue}</Text> : null}
        </VStack>
      )}
      renderItem={renderShot}
    />
  );
}
