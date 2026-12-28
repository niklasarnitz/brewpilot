import { DashPathEffect, Line, type SkPoint } from '@shopify/react-native-skia';

// Marks a target in the shot chart and on progress bars.
export function TargetMark({ from, to }: Readonly<{ from: SkPoint; to: SkPoint }>) {
  return (
    <Line p1={from} p2={to} color="#FFFFFF" strokeWidth={1.5}>
      <DashPathEffect intervals={[5, 4]} />
    </Line>
  );
}
