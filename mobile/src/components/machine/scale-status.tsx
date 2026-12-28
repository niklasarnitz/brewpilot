import { View } from 'react-native';
import { Text } from '@/components/ui/text';
import type { scaleReading } from '@/lib/scales';

// A scale's weight and connection, wherever one is shown. caption replaces the connection of a working scale.
export function ScaleStatus({ grams, label, lost = false, live = true, caption }: Readonly<
  Pick<ReturnType<typeof scaleReading>, 'grams' | 'label'> & { lost?: boolean; live?: boolean; caption?: string }
>) {
  return (
    <View className="flex-row flex-wrap items-baseline justify-between gap-x-3">
      {grams !== null && (
        <Text variant="title" className="font-semibold tabular-nums" tone={live ? 'text' : 'muted'}>{grams.toFixed(1)} g</Text>
      )}
      <Text variant="detail" tone={lost ? 'error' : 'muted'}>{grams === null ? label : caption ?? label}</Text>
    </View>
  );
}
