import { use, useCallback, useMemo, useRef, useState } from 'react';
import {
  FlatList,
  Platform,
  Pressable,
  View,
  type ListRenderItem,
  type NativeScrollEvent,
  type NativeSyntheticEvent,
} from 'react-native';
import { SafeAreaView } from 'react-native-safe-area-context';
import { confirmChange } from '@/lib/confirm-change';
import { ExportDiagnostics } from '@/components/machine/export-diagnostics';
import { Action } from '@/components/ui/action';
import { Card } from '@/components/ui/card';
import { Filter } from '@/components/ui/choice';
import { Field } from '@/components/ui/field';
import { Text } from '@/components/ui/text';
import { MachineContext } from '@/context/machine';
import type { LogLine } from '@/ble/machine-connection';
import { filterLogs } from '@/lib/log-filters';

// Scrolled this little, only the padding below the newest line is hidden.
const endSlack = 16;

// iOS draws the tab bar over the page. On Android the page already ends above it.
const edges = Platform.OS === 'ios' ? ['bottom'] as const : [];

const lineKey = ({ id }: LogLine) => String(id);
const renderLine: ListRenderItem<LogLine> = ({ item }) => (
  <Text selectable variant="detail" className="font-mono">
    <Text variant="detail" tone="muted" className="font-mono">
      {item.time}{' '}
    </Text>
    <Text variant="detail" tone="accent" className="font-mono">
      {item.source}{' '}
    </Text>
    {item.text}
  </Text>
);

export default function Logs() {
  const { lines, clear } = use(MachineContext)!;
  // The lines from when the user scrolled away from the newest one, so that reading older ones is not disturbed.
  const [held, setHeld] = useState<LogLine[]>();
  const [paused, setPaused] = useState<LogLine[]>();
  const [source, setSource] = useState('');
  const [search, setSearch] = useState('');
  const list = useRef<FlatList<LogLine>>(null);
  const buffer = held ?? paused ?? lines;
  const sources = useMemo(() => {
    const names = [...new Set(buffer.map((line) => line.source).filter(Boolean))];
    return ['', ...names.sort((left, right) => left.localeCompare(right))];
  }, [buffer]);
  const sourceIndex = Math.max(0, sources.indexOf(source));
  // Newest first, because the list is inverted: it starts and stays at the newest line without scrolling.
  const shown = useMemo(() => filterLogs(buffer, sources[sourceIndex], search).reverse(), [buffer, sources, sourceIndex, search]);

  const hold = useCallback(({ nativeEvent }: NativeSyntheticEvent<NativeScrollEvent>) => {
    const atEnd = nativeEvent.contentOffset.y <= endSlack;
    setHeld((old) => atEnd ? undefined : old ?? buffer);
  }, [buffer]);
  const jump = useCallback(() => {
    setHeld(undefined);
    list.current?.scrollToOffset({ offset: 0, animated: false });
  }, []);
  const togglePause = useCallback(() => {
    setPaused(paused ? undefined : buffer);
    if (paused) jump();
  }, [buffer, jump, paused]);
  const find = useCallback((text: string) => {
    setHeld(undefined);
    setSearch(text);
  }, []);
  const choose = useCallback((index: number) => {
    setHeld(undefined);
    setSource(sources[index]);
  }, [sources]);
  const confirmClear = useCallback(() => {
    confirmChange('Clear logs?', 'This removes the lines shown in the app.', 'Clear', () => {
      setPaused(undefined);
      setHeld(undefined);
      clear();
    });
  }, [clear]);

  return (
    <SafeAreaView edges={edges} className="flex-1 gap-3 bg-page px-4 pt-4 ios:px-5">
      <Card className="gap-3">
        <Field accessibilityLabel="Search logs" placeholder="Search logs" autoCorrect={false} onChangeText={find} />
        <View className="flex-row">
          <Filter label="Subsystem" options={['All', ...sources.slice(1)]} value={sourceIndex} onChange={choose} />
        </View>
      </Card>
      <View className="flex-row flex-wrap items-center justify-between gap-2">
        <Action label={paused ? 'Resume' : 'Pause'} run={togglePause} />
        <Action destructive label="Clear" off={!buffer.length && !lines.length} run={confirmClear} />
        <ExportDiagnostics />
      </View>
      <View className="mb-3 flex-1">
        <FlatList
          // A new search starts at the newest line again.
          key={`${source}:${search}`}
          ref={list}
          inverted
          className="flex-1 rounded-3xl bg-card"
          // Inverted, the end is the top: few lines start there.
          contentContainerClassName="grow justify-end gap-2 p-4"
          data={shown}
          keyExtractor={lineKey}
          // Enough to fill the screen at once.
          initialNumToRender={40}
          onScroll={hold}
          keyboardShouldPersistTaps="handled"
          ListEmptyComponent={<Text tone="muted">{buffer.length ? 'No matching logs.' : 'Waiting for machine logs…'}</Text>}
          renderItem={renderLine}
        />
        {!!held && shown.length > 0 && (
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
    </SafeAreaView>
  );
}
