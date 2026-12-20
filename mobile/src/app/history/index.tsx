import { use } from 'react';
import { Platform, Pressable, ScrollView, View } from 'react-native';
import { Host, Icon } from '@expo/ui';
import { router } from 'expo-router';
import { TabHeader } from '@/components/machine/tab-header';
import { Card } from '@/components/ui/card';
import { Text } from '@/components/ui/text';
import { MachineContext } from '@/context/machine';
import { shotAmount, shotOutcome, shotTime, shotTitle, tenths } from '@/lib/shot-format';
import { useColors } from '@/theme/colors';

export default function History() {
  const { shots } = use(MachineContext)!;
  const c = useColors();
  return (
    <ScrollView
      className="bg-page"
      contentInsetAdjustmentBehavior="automatic"
      contentContainerClassName="gap-4 px-4 pb-5 ios:px-5"
    >
      <TabHeader title="History" />
      {shots.length ? (
        <Card className="py-0">
          {shots.map((shot, index) => (
            <Pressable
              key={shot.key}
              accessibilityRole="button"
              onPress={() => router.push({ pathname: '/history/[key]', params: { key: shot.key } })}
              className={`flex-row items-center gap-3 border-line py-3 active:opacity-60 ${index ? 'ios:border-t-hairline' : ''}`}
            >
              <View className="flex-1 gap-0.5">
                <Text variant="detail" tone="muted">
                  {shotTime(shot)}
                </Text>
                <Text>{shotTitle(shot)}</Text>
                <Text variant="detail" tone={shot.outcome === 2 ? 'error' : 'muted'}>
                  {shotOutcome(shot)}
                </Text>
              </View>
              <View className="items-end gap-0.5">
                <Text className="tabular-nums">{tenths(shot.duration)} s</Text>
                <Text variant="detail" tone="muted">
                  {shotAmount(shot)}
                </Text>
              </View>
              {Platform.OS === 'ios' && (
                <Host matchContents>
                  <Icon name="chevron.right" size={13} color={c.muted} />
                </Host>
              )}
            </Pressable>
          ))}
        </Card>
      ) : (
        <Card className="gap-2">
          <Text className="font-medium">No shots yet</Text>
          <Text variant="detail" tone="muted">
            Shots of at least 5 seconds appear here. The machine keeps its last 20; this phone keeps
            every shot it has seen, with the weight curve when it watched the shot live.
          </Text>
        </Card>
      )}
    </ScrollView>
  );
}
