import { useState } from 'react';
import { View } from 'react-native';
import { Canvas, Path, Skia } from '@shopify/react-native-skia';
import { Text } from '@/components/ui/text';
import { flowOf, type Sample } from '@/lib/shots';

// Skia cannot draw platform colors; these match systemBlue and systemGreen in dark mode.
const weightColor = '#0A84FF';
const flowColor = '#30D158';

// Weight (g) and flow (g/s) over time, each scaled to its own maximum.
export function ShotChart({ curve, seconds }: { curve: Sample[]; seconds?: number }) {
  const [width, setWidth] = useState(0);
  const height = 160;
  const points = curve.filter((s): s is Sample & { grams: number } => s.grams !== null);
  const flow = flowOf(curve);
  const end = Math.max(seconds ? seconds * 1000 : 0, curve.at(-1)?.t ?? 0, 1000);
  const heaviest = Math.max(0, ...points.map((s) => s.grams));
  const fastest = Math.max(0, ...flow.map((p) => p.flow));
  const top = Math.max(5, heaviest);
  const x = (t: number) => (t / end) * width;
  const line = (values: { t: number; v: number }[], max: number) => {
    const path = Skia.PathBuilder.Make();
    values.forEach(({ t, v }, i) => {
      const y = height - 2 - (Math.max(0, v) / max) * (height - 4);
      if (i) path.lineTo(x(t), y);
      else path.moveTo(x(t), y);
    });
    return path.detach();
  };
  return (
    <View className="gap-2">
      <View
        accessible
        accessibilityLabel={`Weight curve up to ${heaviest.toFixed(1)} grams, flow up to ${fastest.toFixed(1)} grams per second`}
        className="h-40 overflow-hidden rounded-xl bg-page"
        onLayout={(e) => setWidth(e.nativeEvent.layout.width)}
      >
        {width > 0 && (
          <Canvas style={{ width, height }}>
            <Path
              path={line(flow.map((p) => ({ t: p.t, v: p.flow })), Math.max(1, fastest))}
              color={flowColor}
              style="stroke"
              strokeWidth={2}
            />
            <Path
              path={line(points.map((s) => ({ t: s.t, v: s.grams })), top)}
              color={weightColor}
              style="stroke"
              strokeWidth={3}
              strokeJoin="round"
            />
          </Canvas>
        )}
      </View>
      <View className="flex-row flex-wrap justify-between gap-x-3">
        <Text variant="caption" tone="accent">
          Weight · max {heaviest.toFixed(1)} g
        </Text>
        <Text variant="caption" tone="live">
          Flow · max {fastest.toFixed(1)} g/s
        </Text>
        <Text variant="caption" tone="muted">
          {(end / 1000).toFixed(0)} s
        </Text>
      </View>
    </View>
  );
}
