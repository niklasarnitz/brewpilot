import type { PropsWithChildren } from 'react';
import { ScrollView, View } from 'react-native';
import { Text } from '@/components/ui/text';

export function TabHeader({ title }: Readonly<{ title: string }>) {
  return (
    <View className="pt-3">
      <Text accessibilityRole="header" variant="title">
        {title}
      </Text>
    </View>
  );
}

// The first page of a tab. The shot history has a list instead.
export function TabPage({ title, children }: PropsWithChildren<Readonly<{ title: string }>>) {
  return (
    <ScrollView
      className="bg-page"
      contentContainerClassName="gap-4 px-4 pb-5 ios:px-5"
      contentInsetAdjustmentBehavior="automatic"
    >
      <TabHeader title={title} />
      {children}
    </ScrollView>
  );
}
