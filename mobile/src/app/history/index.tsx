import { use } from 'react';
import { FlatList, Pressable, View } from 'react-native';
import { Link } from 'expo-router';
import { TabHeader } from '@/components/machine/tab-header';
import { Card } from '@/components/ui/card';
import { Text } from '@/components/ui/text';
import { MachineContext } from '@/context/machine';
import { shotTitle } from '@/lib/shot-format';
import { ShotRow } from '@/components/shot-row';

export default function History() {
  const { shots, machineId, historyIssue } = use(MachineContext)!;
  return (
    <FlatList
      className="bg-page"
      contentInsetAdjustmentBehavior="automatic"
      contentContainerClassName="gap-3 px-4 pb-5 ios:px-5"
      data={shots}
      keyExtractor={(shot) => shot.key}
      ListHeaderComponent={(
        <View className="gap-3">
          <TabHeader title="History" />
          {historyIssue ? <Text tone="muted" accessibilityRole="alert">{historyIssue}</Text> : null}
          <Link href="/history/archive" asChild>
            <Pressable accessibilityRole="link" className="self-start py-2 active:opacity-60">
              <Text tone="accent">Earlier app history</Text>
            </Pressable>
          </Link>
        </View>
      )}
      renderItem={({ item }) => (
        <Link href={{ pathname: '/history/[key]', params: { key: item.key, machineId } }} asChild>
          <Pressable accessibilityRole="link" className="active:opacity-60">
            <ShotRow shot={item} title={shotTitle(item)} />
          </Pressable>
        </Link>
      )}
      ListEmptyComponent={(
        <Card className="gap-2">
          <Text className="font-medium">No shots yet</Text>
          <Text variant="detail" tone="muted">
            Shots of at least 5 seconds appear here. This phone keeps synced shots, including any
            samples it received, after they roll off the machine’s last 20.
          </Text>
        </Card>
      )}
    />
  );
}
