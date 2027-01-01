import { type PropsWithChildren, useCallback, useState } from 'react';
import { RefreshControl, ScrollView } from 'react-native';
import { useColors } from '@/theme/colors';

export function SettingsScroll({ children, form = false, onRefresh }: PropsWithChildren<{
  form?: boolean;
  // Pull down to run it.
  onRefresh?: () => Promise<unknown>;
}>) {
  const colors = useColors();
  const [refreshing, setRefreshing] = useState(false);
  const refresh = useCallback(async () => {
    setRefreshing(true);
    await onRefresh?.();
    setRefreshing(false);
  }, [onRefresh]);
  return (
    <ScrollView
      automaticallyAdjustKeyboardInsets={form || undefined}
      contentContainerClassName="gap-4 px-4 py-4 ios:px-5"
      contentInsetAdjustmentBehavior="automatic"
      keyboardDismissMode={form ? 'on-drag' : undefined}
      keyboardShouldPersistTaps={form ? 'handled' : undefined}
      refreshControl={onRefresh && (
        <RefreshControl colors={[colors.accent]} onRefresh={refresh} progressBackgroundColor={colors.card}
          refreshing={refreshing} tintColor={colors.muted} />
      )}
    >
      {children}
    </ScrollView>
  );
}
