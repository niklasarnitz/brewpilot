import { View } from 'react-native';
import { buttons, Snapshot } from '@/ble/protocol';
import { Text } from '@/components/ui/text';

// A sketch of the group head: the button rail, the portafilter and the spout.
export function Panel({ group, dual }: Readonly<{ group: Snapshot['groups'][number]; dual: boolean }>) {
  const active = buttons.indexOf(group.button);
  const order = dual ? [0, 1, 4, 2, 3] : [0, 1, 2, 3, 4];
  return (
    <View accessible accessibilityLabel={`Active button: ${group.button}`} className="items-center py-1">
      <View className="w-full max-w-52 flex-row gap-0.5 rounded-md border border-muted p-1">
        {order.map((i) => {
          const lit = i === active || (i === 4 && active === 5);
          return (
            <View
              key={i}
              className={`h-7 flex-1 items-center justify-center rounded border ${lit ? 'border-accent bg-accent' : 'border-muted'}`}
            >
              <Text
                maxFontSizeMultiplier={1.2}
                variant={i === 4 ? 'body' : 'caption'}
                className={lit ? 'text-page' : undefined}
              >
                {i === 4 ? '∞' : i + 1}
              </Text>
            </View>
          );
        })}
      </View>
      <View className="h-2 w-12 border border-t-0 border-muted" />
      <View className="h-3 w-9 rounded-b border border-t-0 border-muted">
        <View className="absolute left-8 top-1.5 h-1.5 w-10 rotate-12 rounded-full bg-muted" />
      </View>
      <View className={`size-2.5 border-x ${group.extracting ? 'border-accent' : 'border-muted'}`} />
    </View>
  );
}
