import { use, useCallback, useRef, useState } from 'react';
import {
  Alert,
  FlatList,
  Pressable,
  ScrollView,
  Share,
  View,
  type NativeScrollEvent,
  type NativeSyntheticEvent,
} from 'react-native';
import { TabHeader } from '@/components/machine/tab-header';
import { Action } from '@/components/ui/action';
import { Text } from '@/components/ui/text';
import { MachineContext } from '@/context/machine';
import type { LogLine } from '@/hooks/use-machine';

const filters = ['All', 'Boiler', 'Network', 'Hardware'] as const;
// How close to the bottom a scroll has to stop to count as being at the latest line.
const followSlack = 32;

export default function Console() {
  const { lines, clear } = use(MachineContext)!;
  const [follow, setFollow] = useState(true);
  const [filter, setFilter] = useState<(typeof filters)[number]>('All');
  const list = useRef<FlatList<LogLine>>(null);
  const shown = filter === 'All' ? lines : lines.filter(({ source }) => {
    if (source === 'BOILER') return filter === 'Boiler';
    if (source === 'WIFI' || source === 'MQTT' || source === 'BLE') return filter === 'Network';
    return filter === 'Hardware';
  });

  // Scrolling back down to the newest line resumes following, as if Jump to latest was tapped.
  const resumeAtEnd = useCallback((event: NativeSyntheticEvent<NativeScrollEvent>) => {
    const { contentOffset, contentSize, layoutMeasurement } = event.nativeEvent;
    if (contentOffset.y + layoutMeasurement.height >= contentSize.height - followSlack)
      setFollow(true);
  }, []);

  function jump() {
    setFollow(true);
    list.current?.scrollToEnd({ animated: true });
  }
  function confirmClear() {
    Alert.alert('Clear logs?', 'This removes the lines shown in the app.', [
      { text: 'Cancel', style: 'cancel' },
      { text: 'Clear', style: 'destructive', onPress: clear },
    ]);
  }

  return (
    <View className="flex-1 gap-3 bg-page px-4 ios:px-5">
      <TabHeader title="Logs" />
      <View className="flex-row items-center justify-end gap-3">
        <Action
          label="Share"
          off={!shown.length}
          run={() =>
            void Share.share({
              message: shown.map((l) => `${l.time}  [${l.source}] ${l.text}`).join('\n'),
            })
          }
        />
        <Action label="Clear" off={!lines.length} run={confirmClear} />
      </View>
      <ScrollView
        horizontal
        showsHorizontalScrollIndicator={false}
        className="-mx-4 grow-0 ios:-mx-5"
        contentContainerClassName="gap-2 px-4 ios:px-5"
      >
        {filters.map((item) => {
          const selected = item === filter;
          return (
            <Pressable
              key={item}
              accessibilityRole="button"
              accessibilityState={{ selected }}
              onPress={() => setFilter(item)}
              className={`min-h-9 justify-center rounded-full px-3.5 active:opacity-70 ${selected ? 'bg-accent' : 'bg-card'}`}
            >
              <Text variant="detail" className={selected ? 'font-semibold text-page' : undefined}>
                {item}
              </Text>
            </Pressable>
          );
        })}
      </ScrollView>
      <View className="mb-3 flex-1">
        <FlatList
          ref={list}
          className="flex-1 rounded-3xl bg-card"
          contentContainerClassName="gap-2 p-4"
          data={shown}
          keyExtractor={(_, i) => String(i)}
          onScrollBeginDrag={() => setFollow(false)}
          onScrollEndDrag={resumeAtEnd}
          onMomentumScrollEnd={resumeAtEnd}
          onContentSizeChange={() => {
            if (follow) list.current?.scrollToEnd({ animated: false });
          }}
          ListEmptyComponent={<Text tone="muted">{filter === 'All' ? 'Waiting for machine logs…' : `No ${filter.toLowerCase()} logs yet.`}</Text>}
          renderItem={({ item }) => (
            <Text selectable variant="detail" className="font-mono">
              <Text variant="detail" tone="muted" className="font-mono">
                {item.time}{' '}
              </Text>
              <Text variant="detail" tone="accent" className="font-mono">
                {item.source}{' '}
              </Text>
              {item.text}
            </Text>
          )}
        />
        {!follow && shown.length > 0 && (
          <Pressable
            accessibilityRole="button"
            onPress={jump}
            className="absolute bottom-4 self-center rounded-full bg-accent px-4 py-2 active:opacity-70"
          >
            <Text variant="detail" className="font-semibold text-page">
              Jump to latest
            </Text>
          </Pressable>
        )}
      </View>
    </View>
  );
}
