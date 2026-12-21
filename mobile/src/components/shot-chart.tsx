import { useState } from 'react';
import { View } from 'react-native';
import { Canvas, Path, Skia } from '@shopify/react-native-skia';
import { Text } from '@/components/ui/text';
import { flowOf, type Sample } from '@/lib/shots';

// Skia cannot draw platform colors; these match systemBlue and systemGreen in dark mode.
const weightColor = '#0A84FF';
const flowColor = '#30D158';

// During calibration compare the two sensor readings instead of deriving flow from weight.
export function ShotChart({ curve, seconds, calibration = false }: Readonly<{
  curve: Sample[];
  seconds?: number;
  calibration?: boolean;
}>) {
  const [width, setWidth] = useState(0);
  const height = 160;
  const points = curve.filter((s): s is Sample & { grams: number } => s.grams !== null);
  const showPulses = calibration || points.length === 0;
  const series = showPulses
    ? curve.map((s) => ({ t: s.t, v: s.pulses }))
    : flowOf(curve).map((p) => ({ t: p.t, v: p.flow }));
  const end = Math.max(seconds ? seconds * 1000 : 0, curve.at(-1)?.t ?? 0, 1000);
  const heaviest = points.reduce((max, sample) => Math.max(max, sample.grams), 0);
  const peak = series.reduce((max, point) => Math.max(max, point.v), 0);
  const legend = showPulses ? `${peak} pulses` : `Flow · max ${peak.toFixed(1)} g/s`;
  const top = Math.max(5, heaviest);
  const x = (t: number) => (t / end) * width;
  const line = (values: { t: number; v: number }[], max: number) => {
    const path = Skia.PathBuilder.Make();
    values.forEach(({ t, v }, i) => {
      const y = height - 2 - (Math.max(0, v) / max) * (height - 4);
      if (i && t - values[i - 1].t <= 1000) path.lineTo(x(t), y);
      else path.moveTo(x(t), y);
    });
    return path.detach();
  };
  return (
    <View className="gap-2">
      <View
        accessible
        accessibilityLabel={points.length ? `Weight curve up to ${heaviest.toFixed(1)} grams, ${legend}` : `Pulse curve, ${legend}`}
        className="h-40 overflow-hidden rounded-xl bg-page"
        onLayout={(e) => setWidth(e.nativeEvent.layout.width)}
      >
        {width > 0 && (
          <Canvas style={{ width, height }}>
            <Path
              path={line(series, Math.max(1, peak))}
              color={flowColor}
              style="stroke"
              strokeWidth={calibration ? 4 : 2}
            />
            <Path
              path={line(points.map((s) => ({ t: s.t, v: s.grams })), top)}
              color={weightColor}
              style="stroke"
              strokeWidth={calibration ? 2 : 3}
              strokeJoin="round"
            />
          </Canvas>
        )}
      </View>
      <View className="flex-row flex-wrap justify-between gap-x-3">
        {points.length > 0 && (
          <Text variant="caption" className="text-chart-weight">
            Weight · max {heaviest.toFixed(1)} g
          </Text>
        )}
        <Text variant="caption" className="text-chart-flow">
          {legend}
        </Text>
        <Text variant="caption" tone="muted">
          {(end / 1000).toFixed(0)} s
        </Text>
      </View>
    </View>
  );
}
