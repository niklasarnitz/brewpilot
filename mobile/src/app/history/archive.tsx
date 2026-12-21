import { useCallback, useState } from 'react';
import { FlatList, Pressable } from 'react-native';
import { Link, useFocusEffect } from 'expo-router';
import { ShotRow } from '@/components/shot-row';
import { Text } from '@/components/ui/text';
import { shotTitle } from '@/lib/shot-format';
import { loadShotArchive } from '@/lib/shot-store';

export default function ShotArchive() {
  const [rows, setRows] = useState<Awaited<ReturnType<typeof loadShotArchive>>>();
  const [failed, setFailed] = useState(false);
  useFocusEffect(useCallback(() => {
    let active = true;
    void loadShotArchive().then(
      (rows) => { if (active) { setRows(rows); setFailed(false); } },
      () => { if (active) setFailed(true); },
    );
    return () => { active = false; };
  }, []));

  const emptyMessage = rows ? 'No earlier shots saved.' : 'Loading earlier shots…';
  return (
    <FlatList
      contentInsetAdjustmentBehavior="automatic"
      contentContainerClassName="gap-3 px-4 py-4 ios:px-5"
      data={rows}
      keyExtractor={({ machine, shot }) => JSON.stringify([machine, shot.key])}
      ListHeaderComponent={(
        <Text tone="muted">Earlier app versions saved shots by machine name. This archive keeps them separate from identified machines.</Text>
      )}
      ListEmptyComponent={(
        <Text>{failed ? 'Could not load earlier shots.' : emptyMessage}</Text>
      )}
      renderItem={({ item: { machine, shot } }) => (
        <Link href={{ pathname: '/history/[key]', params: { key: shot.key, archive: machine } }} asChild>
          <Pressable accessibilityRole="link" className="active:opacity-60">
            <ShotRow shot={shot} title={`${machine} · ${shotTitle(shot)}`} />
          </Pressable>
        </Link>
      )}
    />
  );
}
