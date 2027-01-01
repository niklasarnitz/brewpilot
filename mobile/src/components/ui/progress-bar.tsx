import { Canvas, Group, Rect, rect, RoundedRect, rrect, vec } from '@shopify/react-native-skia';
import { useCallback, useState } from 'react';
import { type LayoutChangeEvent, View } from 'react-native';
import { TargetMark } from '@/components/ui/target-mark';
import { progressParts } from '@/lib/progress';

// Skia cannot draw platform colors. The fill matches the weight in the shot chart.
const fillColor = '#0A84FF';
const dripColor = '#8EC5FF';
const trackColor = '#8E8E9340';
const height = 16;

// Pulses, weight or time towards a target. closed is where the drip starts. exact is for a shot that stops right at its
// target: the bar ends there, without a mark. Without a label the text next to the bar has to say the same.
export function ProgressBar({ amount, target, closed, exact = false, label }: Readonly<{
  amount: number | null; closed?: number; exact?: boolean; label?: string; target: number;
}>) {
  const [width, setWidth] = useState(0);
  const measure = useCallback((e: LayoutChangeEvent) => setWidth(e.nativeEvent.layout.width), []);
  const bar = progressParts(amount, target, closed, exact ? 1 : undefined);
  return (
    <View
      accessibilityLabel={label}
      accessible={!!label}
      aria-hidden={!label}
      className="h-4"
      onLayout={measure}
    >
      {width > 0 && (
        <Canvas style={{ width, height }}>
          <RoundedRect color={trackColor} height={8} r={4} width={width} x={0} y={4} />
          <Group clip={rrect(rect(0, 4, width, 8), 4, 4)}>
            {/* A shape as long as the track, ending at the amount, rounds the end at any length. */}
            <Group clip={rrect(rect((bar.fill + bar.drip - 1) * width, 4, width, 8), 4, 4)}>
              <Rect color={fillColor} height={8} width={bar.fill * width} x={0} y={4} />
              <Rect color={dripColor} height={8} width={bar.drip * width} x={bar.fill * width} y={4} />
            </Group>
          </Group>
          {!exact && <TargetMark from={vec(bar.target * width, 1)} to={vec(bar.target * width, height - 1)} />}
        </Canvas>
      )}
    </View>
  );
}
