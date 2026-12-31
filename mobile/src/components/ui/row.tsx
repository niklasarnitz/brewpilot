import { type Href, router } from 'expo-router';
import { Children, type ComponentProps, type PropsWithChildren, type ReactNode, useCallback } from 'react';
import { Pressable, View } from 'react-native';
import { Chevron } from '@/components/ui/chevron';
import { Column } from '@/components/ui/column';
import { Text } from '@/components/ui/text';
import { leaveGuard } from '@/hooks/use-leave-guard';

type RowProps = Readonly<{ label: string; tone?: ComponentProps<typeof Text>['tone']; value?: number | string }>;

// A column of rows, with dividers on iOS.
export function Rows({ children }: PropsWithChildren) {
  return (
    <Column spacing="none">
      {Children.toArray(children).map((child, i) => (
        <View key={i} className={i ? 'border-line ios:border-t-hairline' : undefined}>{child}</View>
      ))}
    </Column>
  );
}

// A label with its value. An error colors both.
export function Row({ label, value, tone = 'muted' }: RowProps) {
  return (
    <View className="flex-row items-center gap-3 py-1.5">
      <Text className="min-w-20 flex-1" tone={tone === 'error' ? 'error' : 'text'}>{label}</Text>
      <Text className="shrink text-right tabular-nums" selectable tone={tone}>{value}</Text>
    </View>
  );
}

// Opens another page. An error colors the label too. A page of another tab needs withAnchor, so that Back stays in its tab.
export function LinkRow({ icon, label, detail, value, tone = 'muted', href, withAnchor, off = false }: Readonly<{
  detail?: string; href: Href; icon?: ReactNode; off?: boolean; withAnchor?: boolean;
}> & RowProps) {
  const open = useCallback(() => leaveGuard.leave(() => router.push(href, { withAnchor })), [href, withAnchor]);
  return (
    <Pressable
      accessibilityRole="button"
      accessibilityState={{ disabled: off }}
      className={`min-h-12 flex-row items-center gap-3 py-2 active:opacity-60 ${off ? 'opacity-40' : ''}`}
      disabled={off}
      onPress={open}
    >
      {icon}
      <View className="min-w-28 flex-1">
        <Text tone={tone === 'error' ? 'error' : 'text'}>{label}</Text>
        {!!detail && <Text tone="muted" variant="detail">{detail}</Text>}
      </View>
      {!!value && <Text className="shrink text-right" tone={tone}>{value}</Text>}
      <Chevron />
    </Pressable>
  );
}
