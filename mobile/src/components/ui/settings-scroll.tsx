import type { PropsWithChildren } from 'react';
import { ScrollView } from 'react-native';

export function SettingsScroll({ children, form = false }: PropsWithChildren<{ form?: boolean }>) {
  return (
    <ScrollView
      contentInsetAdjustmentBehavior="automatic"
      contentContainerClassName="gap-4 px-4 py-4 ios:px-5"
      automaticallyAdjustKeyboardInsets={form || undefined}
      keyboardDismissMode={form ? 'on-drag' : undefined}
      keyboardShouldPersistTaps={form ? 'handled' : undefined}
    >
      {children}
    </ScrollView>
  );
}
