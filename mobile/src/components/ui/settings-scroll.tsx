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
      contentInsetAdjustmentBehavior="automatic"
      contentContainerClassName="gap-4 px-4 py-4 ios:px-5"
      automaticallyAdjustKeyboardInsets={form || undefined}
      keyboardDismissMode={form ? 'on-drag' : undefined}
      keyboardShouldPersistTaps={form ? 'handled' : undefined}
      refreshControl={onRefresh && (
        <RefreshControl refreshing={refreshing} onRefresh={() => void refresh()} tintColor={colors.muted}
          colors={[colors.accent]} progressBackgroundColor={colors.card} />
      )}
    >
      {children}
    </ScrollView>
  );
}
