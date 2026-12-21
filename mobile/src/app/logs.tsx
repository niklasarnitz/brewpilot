import { use, useCallback, useMemo, useRef, useState } from 'react';
import {
  Alert,
  FlatList,
  Pressable,
  View,
  type NativeScrollEvent,
  type NativeSyntheticEvent,
} from 'react-native';
import { Choice } from '@/components/machine/command-page';
import { ExportDiagnostics } from '@/components/machine/export-diagnostics';
import { TabHeader } from '@/components/machine/tab-header';
import { Action } from '@/components/ui/action';
import { Field } from '@/components/ui/field';
import { Text } from '@/components/ui/text';
import { MachineContext } from '@/context/machine';
import type { LogLine } from '@/hooks/use-machine';
import { filterLogs, logSeverities } from '@/lib/log-filters';

// How close to the bottom a scroll has to stop to count as being at the latest line.
const followSlack = 32;

export default function Console() {
  const { lines, clear } = use(MachineContext)!;
  const [follow, setFollow] = useState(true);
  const [paused, setPaused] = useState<LogLine[]>();
  const [source, setSource] = useState('');
  const [severity, setSeverity] = useState(0);
  const [search, setSearch] = useState('');
  const list = useRef<FlatList<LogLine>>(null);
  const buffer = paused ?? lines;
  const sources = useMemo(() => {
    const names = [...new Set(buffer.map((line) => line.source).filter(Boolean))];
    return ['', ...names.sort((left, right) => left.localeCompare(right))];
  }, [buffer]);
  const sourceIndex = Math.max(0, sources.indexOf(source));
  const shown = useMemo(() => filterLogs(buffer, sources[sourceIndex], severity, search), [buffer, sources, sourceIndex, severity, search]);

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
      { text: 'Clear', style: 'destructive', onPress: () => { setPaused(undefined); clear(); } },
    ]);
  }

  return (
    <View className="flex-1 gap-3 bg-page px-4 ios:px-5">
      <TabHeader title="Logs" />
      <Field accessibilityLabel="Search logs" placeholder="Search logs" autoCorrect={false} onChangeText={setSearch} />
      <View className="flex-row flex-wrap items-center justify-between gap-2">
        <Choice label="Subsystem" options={['All', ...sources.slice(1)]} value={sourceIndex} onChange={(index) => setSource(sources[index])} />
        <Choice label="Severity" options={logSeverities} value={severity} onChange={setSeverity} />
      </View>
      <View className="flex-row flex-wrap items-center justify-between gap-2">
        <Action label={paused ? 'Resume' : 'Pause'} run={() => { setPaused(paused ? undefined : lines); if (paused) jump(); }} />
        <Action label="Clear" off={!buffer.length && !lines.length} run={confirmClear} />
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
          onContentSizeChange={() => {
            if (follow) list.current?.scrollToEnd({ animated: false });
          }}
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
