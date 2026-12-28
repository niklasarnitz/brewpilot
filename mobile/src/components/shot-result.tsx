import type { ReactNode } from 'react';
import { View } from 'react-native';
import { DoseName } from '@/components/dose-name';
import { ShotChart } from '@/components/shot-chart';
import { Card } from '@/components/ui/card';
import { Text } from '@/components/ui/text';
import { formatCount } from '@/lib/format';
import { shotTarget, tenths } from '@/lib/shot-format';
import { samplesMissing, weightsOf, type Sample, type Shot } from '@/lib/shots';

type Result = Pick<Shot, 'button' | 'duration' | 'weight' | 'pulses' | 'targetWeight' | 'targetPulses' | 'incomplete'>;

// A finished shot, on the Machine tab and in the history: time, weight, and the chart if a scale weighed it.
// Without a weight its pulses stand there.
export function ShotResult({ shot, name, curve, lead, close, children }: Readonly<{
  shot: Result;
  name: string;
  curve?: Sample[];
  lead?: string; // Above the name.
  close?: ReactNode;
  children?: ReactNode; // Below the chart.
}>) {
  const seconds = shot.duration / 10;
  // Without weights a curve would only show pulses climbing steadily.
  const weighed = curve && weightsOf(curve).length ? curve : undefined;
  // The chart names the target weight in its legend.
  const target = weighed && shot.targetWeight ? '' : shotTarget(shot);
  return (
    <Card className="gap-3">
      <View className="flex-row items-center justify-between gap-3">
        <View className="flex-1 gap-0.5">
          {!!lead && <Text variant="detail" tone="muted">{lead}</Text>}
          <DoseName button={shot.button} name={name} variant="headline" />
        </View>
        {close}
      </View>
      <View className="flex-row flex-wrap items-end justify-between gap-3">
        <Text variant="display" className="tabular-nums">{shot.incomplete ? '≥ ' : ''}{tenths(shot.duration)} s</Text>
        <View className="items-end gap-1">
          {!!target && <Text variant="detail" tone="muted">{target}</Text>}
          {shot.weight === null ? (
            <Text variant="display" className="tabular-nums">{formatCount(shot.pulses)}<Text variant="headline"> pulses</Text></Text>
          ) : <Text variant="display" className="tabular-nums">{tenths(shot.weight)} g</Text>}
        </View>
      </View>
      {weighed && (
        <ShotChart curve={weighed} seconds={seconds} target={shot.targetWeight / 10}
          weightShown={shot.weight !== null} />
      )}
      {weighed && samplesMissing(weighed, seconds) && (
        <Text variant="detail" tone="muted">Some samples are missing from this curve.</Text>
      )}
      {children}
    </Card>
  );
}
