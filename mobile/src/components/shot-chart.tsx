import { useState } from 'react';
import { Platform, View } from 'react-native';
import { Canvas, DashPathEffect, Line, matchFont, Path, Skia, Text as Label, vec } from '@shopify/react-native-skia';
import { Text } from '@/components/ui/text';
import { chartAxis, flowOf, weightsOf, type Sample } from '@/lib/shots';

// Skia cannot draw platform colors; these match systemBlue, systemGreen, separator and labels in dark mode.
const weightColor = '#0A84FF';
const flowColor = '#30D158';
const gridColor = '#38383A';
const labelColor = '#98989F';
const targetColor = '#FFFFFF';
const font = matchFont({ fontFamily: Platform.select({ ios: 'Helvetica', default: 'sans-serif' }), fontSize: 11 });

type Axis = ReturnType<typeof chartAxis>;
type Point = { t: number; v: number };

const inset = { left: 28, right: 12, top: 6 };
const ticks = ({ step, top }: Axis) => Array.from({ length: top / step + 1 }, (_, i) => i * step);

function Plot({ points, axis, time, color, height, target, showTime }: Readonly<{
  points: Point[];
  axis: Axis;
  time: Axis;
  color: string;
  height: number;
  target?: number;
  showTime?: boolean;
}>) {
  const [width, setWidth] = useState(0);
  const right = width - inset.right;
  const bottom = inset.top + height;
  const x = (seconds: number) => inset.left + (seconds / time.top) * (right - inset.left);
  const y = (value: number) => bottom - (Math.min(axis.top, Math.max(0, value)) / axis.top) * height;
  const path = Skia.PathBuilder.Make();
  points.forEach(({ t, v }, i) => {
    // Lost samples leave a gap instead of an invented line.
    if (i && t - points[i - 1].t <= 1000) path.lineTo(x(t / 1000), y(v));
    else path.moveTo(x(t / 1000), y(v));
  });
  return (
    <View onLayout={(e) => setWidth(e.nativeEvent.layout.width)}>
      <Canvas style={{ width, height: bottom + (showTime ? 20 : 6) }}>
        {ticks(axis).map((value) => (
          <Line key={`v${value}`} p1={vec(inset.left, y(value))} p2={vec(right, y(value))} color={gridColor} strokeWidth={1} />
        ))}
        {ticks(axis).map((value) => (
          <Label key={`l${value}`} font={font} text={`${value}`} color={labelColor}
            x={inset.left - 6 - font.measureText(`${value}`).width} y={y(value) + 4} />
        ))}
        {ticks(time).map((value) => (
          <Line key={`t${value}`} p1={vec(x(value), inset.top)} p2={vec(x(value), bottom)} color={gridColor} strokeWidth={1} />
        ))}
        {showTime && ticks(time).map((value) => {
          const text = value === time.top ? `${value} s` : `${value}`;
          const size = font.measureText(text).width;
          return <Label key={`s${value}`} font={font} text={text} color={labelColor}
            x={Math.min(x(value) - size / 2, width - size)} y={bottom + 16} />;
        })}
        {!!target && (
          <Line p1={vec(inset.left, y(target))} p2={vec(right, y(target))} color={targetColor} strokeWidth={1.5}>
            <DashPathEffect intervals={[5, 4]} />
          </Line>
        )}
        <Path path={path.detach()} color={color} style="stroke" strokeWidth={2.5} strokeJoin="round" />
      </Canvas>
    </View>
  );
}

// Weight and flow of one weighed shot. Most shots share the same axes, so their curves compare at a glance;
// only a heavier, faster or longer shot extends them.
export function ShotChart({ curve, seconds, target, final }: Readonly<{
  curve: Sample[];
  seconds: number;
  target?: number; // Grams.
  final?: number | null; // Grams, once the shot is over.
}>) {
  const weights = weightsOf(curve);
  const flow = flowOf(curve);
  const heaviest = weights.reduce((max, point) => Math.max(max, point.v), 0);
  const fastest = flow.reduce((max, point) => Math.max(max, point.v), 0);
  const time = chartAxis(Math.max(seconds, (curve.at(-1)?.t ?? 0) / 1000), 30, [10, 20, 30, 60, 120, 300, 600]);
  const weightLegend = final == null ? `Weight · max ${heaviest.toFixed(1)} g` : `Weight · final ${final.toFixed(1)} g`;
  const targetLegend = target ? `Target ${target.toFixed(1)} g` : '';
  const flowLegend = `Flow · max ${fastest.toFixed(1)} g/s`;
  return (
    <View
      accessible
      accessibilityLabel={[weightLegend, targetLegend, flowLegend].filter(Boolean).join(', ')}
      className="gap-1"
    >
      <View className="flex-row flex-wrap justify-between gap-x-3">
        <Text variant="caption" className="text-chart-weight">{weightLegend}</Text>
        {!!targetLegend && <Text variant="caption">- - {targetLegend}</Text>}
      </View>
      <Plot points={weights} axis={chartAxis(Math.max(heaviest, target ?? 0), 40, [10, 20, 50, 100, 250])}
        time={time} color={weightColor} height={132} target={target} />
      <Text variant="caption" className="text-chart-flow">{flowLegend}</Text>
      {/* A knocked cup reads as a huge flow. Cut it off at 10 g/s so it cannot flatten the rest. */}
      <Plot points={flow} axis={chartAxis(Math.min(10, fastest), 4, [2, 5])}
        time={time} color={flowColor} height={60} showTime />
    </View>
  );
}
