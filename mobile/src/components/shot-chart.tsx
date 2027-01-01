import { Canvas, Text as Label, Line, matchFont, Path, Skia, vec } from '@shopify/react-native-skia';
import { useCallback, useState } from 'react';
import { type LayoutChangeEvent, Platform, View } from 'react-native';
import { TargetMark } from '@/components/ui/target-mark';
import { Text } from '@/components/ui/text';
import { VStack } from '@/components/ui/vstack';
import { chartAxis, flowOf, type Sample, weightsOf } from '@/lib/shots';

// Skia cannot draw platform colors; these match systemBlue, systemGreen, separator and labels in dark mode.
const weightColor = '#0A84FF';
const flowColor = '#30D158';
const gridColor = '#38383A';
const labelColor = '#98989F';
const font = matchFont({ fontFamily: Platform.select({ ios: 'Helvetica', default: 'sans-serif' }), fontSize: 11 });

type Axis = ReturnType<typeof chartAxis>;
type Point = { t: number; v: number };

const inset = { left: 28, right: 12, top: 6 };
const ticks = ({ step, top }: Axis) => Array.from({ length: top / step + 1 }, (_, i) => i * step);

function highest(points: readonly Point[]) {
  let max = 0;
  for (const { v } of points) max = Math.max(max, v);
  return max;
}

function Plot({ points, axis, time, color, height, target, showTime }: Readonly<{
  axis: Axis;
  color: string;
  height: number;
  points: Point[];
  showTime?: boolean;
  target?: number;
  time: Axis;
}>) {
  const [width, setWidth] = useState(0);
  const measure = useCallback((e: LayoutChangeEvent) => setWidth(e.nativeEvent.layout.width), []);
  const right = width - inset.right;
  const bottom = inset.top + height;
  const x = (seconds: number) => inset.left + (seconds / time.top) * (right - inset.left);
  const y = (value: number) => bottom - (Math.min(axis.top, Math.max(0, value)) / axis.top) * height;
  const path = Skia.PathBuilder.Make();
  for (const [i, { t, v }] of points.entries()) {
    // Lost samples leave a gap instead of an invented line.
    if (i && t - points[i - 1].t <= 1000) path.lineTo(x(t / 1000), y(v));
    else path.moveTo(x(t / 1000), y(v));
  }
  return (
    <View onLayout={measure}>
      <Canvas style={{ width, height: bottom + (showTime ? 20 : 6) }}>
        {ticks(axis).map((value) => (
          <Line key={`v${value}`} color={gridColor} p1={vec(inset.left, y(value))} p2={vec(right, y(value))} strokeWidth={1} />
        ))}
        {ticks(axis).map((value) => (
          <Label key={`l${value}`} color={labelColor} font={font} text={`${value}`}
            x={inset.left - 6 - font.measureText(`${value}`).width} y={y(value) + 4} />
        ))}
        {ticks(time).map((value) => (
          <Line key={`t${value}`} color={gridColor} p1={vec(x(value), inset.top)} p2={vec(x(value), bottom)} strokeWidth={1} />
        ))}
        {showTime && ticks(time).map((value) => {
          const text = value === time.top ? `${value} s` : `${value}`;
          const size = font.measureText(text).width;
          return <Label key={`s${value}`} color={labelColor} font={font} text={text}
            x={Math.min(x(value) - size / 2, width - size)} y={bottom + 16} />;
        })}
        {!!target && <TargetMark from={vec(inset.left, y(target))} to={vec(right, y(target))} />}
        <Path color={color} path={path.detach()} strokeJoin="round" strokeWidth={2.5} style="stroke" />
      </Canvas>
    </View>
  );
}

// Weight and flow of one weighed shot. Most shots share the same axes, so their curves compare at a glance;
// only a heavier, faster or longer shot extends them.
export function ShotChart({ curve, seconds, target, weightShown }: Readonly<{
  curve: Sample[];
  seconds: number;
  target?: number; // Grams.
  weightShown?: boolean; // The final weight stands next to the chart.
}>) {
  const weights = weightsOf(curve);
  const flow = flowOf(curve);
  const heaviest = highest(weights);
  const fastest = highest(flow);
  const time = chartAxis(Math.max(seconds, (curve.at(-1)?.t ?? 0) / 1000), 30, [10, 20, 30, 60, 120, 300, 600]);
  const weightLegend = weightShown ? 'Weight' : `Weight · max ${heaviest.toFixed(1)} g`;
  const targetLegend = target ? `Target ${target.toFixed(1)} g` : '';
  const flowLegend = `Flow · max ${fastest.toFixed(1)} g/s`;
  return (
    <VStack
      accessibilityLabel={[weightLegend, targetLegend, flowLegend].filter(Boolean).join(', ')}
      accessible
      spacing={1}
    >
      <View className="flex-row flex-wrap justify-between gap-x-3">
        <Text className="text-chart-weight" variant="caption">{weightLegend}</Text>
        {!!targetLegend && <Text variant="caption">- - {targetLegend}</Text>}
      </View>
      <Plot axis={chartAxis(Math.max(heaviest, target ?? 0), 40, [10, 20, 50, 100, 250])} color={weightColor}
        height={132} points={weights} target={target} time={time} />
      <Text className="text-chart-flow" variant="caption">{flowLegend}</Text>
      {/* A knocked cup reads as a huge flow. Cut it off at 10 g/s so it cannot flatten the rest. */}
      <Plot axis={chartAxis(Math.min(10, fastest), 4, [2, 5])} color={flowColor}
        height={60} points={flow} showTime time={time} />
    </VStack>
  );
}
