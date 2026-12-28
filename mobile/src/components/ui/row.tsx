import { Children, type ComponentProps, type PropsWithChildren, type ReactNode, useCallback } from 'react';
import { Pressable, View } from 'react-native';
import { router, type Href } from 'expo-router';
import { Chevron } from '@/components/ui/chevron';
import { Text } from '@/components/ui/text';
import { leaveGuard } from '@/hooks/use-leave-guard';

type RowProps = Readonly<{ label: string; value?: string | number; tone?: ComponentProps<typeof Text>['tone'] }>;

// Stacks rows, with dividers on iOS.
export function Rows({ children }: PropsWithChildren) {
  return (
    <View>
      {Children.toArray(children).map((child, i) => (
        <View key={i} className={i ? 'border-line ios:border-t-hairline' : undefined}>{child}</View>
      ))}
    </View>
  );
}

// A label with its value. An error colors both. Screen readers get spoken instead of the label.
export function Row({ icon, label, spoken, value, tone = 'muted' }: RowProps & Readonly<{ icon?: ReactNode; spoken?: string }>) {
  return (
    <View className="flex-row items-center gap-3 py-1.5">
      {icon}
      <Text tone={tone === 'error' ? 'error' : 'text'} accessibilityLabel={spoken} className="min-w-20 flex-1">{label}</Text>
      <Text selectable tone={tone} className="shrink text-right tabular-nums">{value}</Text>
    </View>
  );
}

// Opens another page. An error colors the label too. A page of another tab needs withAnchor, so that Back stays in its tab.
export function LinkRow({ icon, label, detail, value, tone = 'muted', href, withAnchor, off = false }: RowProps & Readonly<{
  icon?: ReactNode; detail?: string; href: Href; withAnchor?: boolean; off?: boolean;
}>) {
  const open = useCallback(() => leaveGuard.leave(() => router.push(href, { withAnchor })), [href, withAnchor]);
  return (
    <Pressable
      accessibilityRole="button"
      accessibilityState={{ disabled: off }}
      disabled={off}
      onPress={open}
      className={`min-h-12 flex-row items-center gap-3 py-2 active:opacity-60 ${off ? 'opacity-40' : ''}`}
    >
      {icon}
      <View className="min-w-28 flex-1">
        <Text tone={tone === 'error' ? 'error' : 'text'}>{label}</Text>
        {!!detail && <Text variant="detail" tone="muted">{detail}</Text>}
      </View>
      {!!value && <Text tone={tone} className="shrink text-right">{value}</Text>}
      <Chevron />
    </Pressable>
  );
}
