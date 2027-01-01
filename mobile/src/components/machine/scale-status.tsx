import { View } from 'react-native';
import { Text } from '@/components/ui/text';
import type { scaleReading } from '@/lib/scales';

// A scale's weight and connection, wherever one is shown. caption replaces the connection of a working scale.
export function ScaleStatus({ grams, label, lost = false, caption }: Readonly<
  Pick<ReturnType<typeof scaleReading>, 'grams' | 'label'> & { caption?: string; lost?: boolean }
>) {
  return (
    <View className="flex-row flex-wrap items-baseline justify-between gap-x-3">
      {grams !== null && (
        <Text className="font-semibold tabular-nums" variant="title">{grams.toFixed(1)} g</Text>
      )}
      <Text tone={lost ? 'error' : 'muted'} variant="detail">{grams === null ? label : caption ?? label}</Text>
    </View>
  );
}
