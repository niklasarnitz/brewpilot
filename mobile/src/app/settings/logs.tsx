import { use, useCallback, useMemo, useRef, useState } from 'react';
import {
  FlatList,
  Pressable,
  View,
  type NativeScrollEvent,
  type NativeSyntheticEvent,
} from 'react-native';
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

// How close to the bottom a scroll has to stop to count as being at the latest line.
const followSlack = 32;

export default function Logs() {
  const { lines, clear } = use(MachineContext)!;
  const [follow, setFollow] = useState(true);
  const [paused, setPaused] = useState<LogLine[]>();
  const [source, setSource] = useState('');
  const [search, setSearch] = useState('');
  const list = useRef<FlatList<LogLine>>(null);
  const buffer = paused ?? lines;
  const sources = useMemo(() => {
    const names = [...new Set(buffer.map((line) => line.source).filter(Boolean))];
    return ['', ...names.sort((left, right) => left.localeCompare(right))];
  }, [buffer]);
  const sourceIndex = Math.max(0, sources.indexOf(source));
  const shown = useMemo(() => filterLogs(buffer, sources[sourceIndex], search), [buffer, sources, sourceIndex, search]);

  // Scrolling back down to the newest line resumes following, as if Jump to latest was tapped.
  const resumeAtEnd = useCallback((event: NativeSyntheticEvent<NativeScrollEvent>) => {
    const { contentOffset, contentSize, layoutMeasurement } = event.nativeEvent;
    if (contentOffset.y + layoutMeasurement.height >= contentSize.height - followSlack)
      setFollow(true);
  }, []);

  // The list's own scrollToEnd estimates where the end is, without the padding, the gaps and the height of lines
  // it has not measured yet, so it stops before the last line is fully visible. The scroll view knows the real end.
  function scrollToEnd(animated: boolean) {
    list.current?.getNativeScrollRef()?.scrollToEnd({ animated });
  }
  function stayAtEnd() {
    if (follow) scrollToEnd(false);
  }
  function jump() {
    setFollow(true);
    scrollToEnd(true);
  }
  function confirmClear() {
    confirmChange('Clear logs?', 'This removes the lines shown in the app.', 'Clear', () => {
      setPaused(undefined);
      clear();
    });
  }

  return (
    <View className="flex-1 gap-3 bg-page px-4 pt-4 ios:px-5">
      <Card className="gap-3">
        <Field accessibilityLabel="Search logs" placeholder="Search logs" autoCorrect={false} onChangeText={setSearch} />
        <View className="flex-row">
          <Filter label="Subsystem" options={['All', ...sources.slice(1)]} value={sourceIndex} onChange={(index) => setSource(sources[index])} />
        </View>
      </Card>
      <View className="flex-row flex-wrap items-center justify-between gap-2">
        <Action label={paused ? 'Resume' : 'Pause'} run={() => { setPaused(paused ? undefined : lines); if (paused) jump(); }} />
        <Action destructive label="Clear" off={!buffer.length && !lines.length} run={confirmClear} />
        <ExportDiagnostics />
      </View>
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
          onContentSizeChange={stayAtEnd}
          // The keyboard and the banner above the tabs change the height of the list.
          onLayout={stayAtEnd}
          keyboardShouldPersistTaps="handled"
          ListEmptyComponent={<Text tone="muted">{buffer.length ? 'No matching logs.' : 'Waiting for machine logs…'}</Text>}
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
