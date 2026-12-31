import type { ReactNode } from 'react';
import { View } from 'react-native';
import { DoseName } from '@/components/dose-name';
import { ShotChart } from '@/components/shot-chart';
import { Card } from '@/components/ui/card';
import { Text } from '@/components/ui/text';
import { VStack } from '@/components/ui/vstack';
import { formatCount, tenths } from '@/lib/format';
import { shotTarget } from '@/lib/shot-format';
import { type Sample, samplesMissing, type Shot, weightsOf } from '@/lib/shots';

type Result = Pick<Shot, 'button' | 'duration' | 'incomplete' | 'pulses' | 'targetPulses' | 'targetWeight' | 'weight'>;

// A finished shot, on the Machine tab and in the history: time, weight, and the chart if a scale weighed it.
// Without a weight its pulses stand there.
export function ShotResult({ shot, name, curve, lead, close, children }: Readonly<{
  children?: ReactNode; // Below the chart.
  close?: ReactNode;
  curve?: Sample[];
  lead?: string; // Above the name.
  name: string;
  shot: Result;
}>) {
  const seconds = shot.duration / 10;
  // Without weights a curve would only show pulses climbing steadily.
  const weighed = curve && weightsOf(curve).length > 0 ? curve : undefined;
  // The chart names the target weight in its legend.
  const target = weighed && shot.targetWeight ? '' : shotTarget(shot);
  return (
    <Card spacing={3}>
      <View className="flex-row items-center justify-between gap-3">
        <VStack className="flex-1" spacing={0.5}>
          {!!lead && <Text tone="muted" variant="detail">{lead}</Text>}
          <DoseName button={shot.button} name={name} variant="headline" />
        </VStack>
        {close}
      </View>
      <View className="flex-row flex-wrap items-end justify-between gap-3">
        <Text className="tabular-nums" variant="display">{shot.incomplete ? '≥ ' : ''}{tenths(shot.duration)} s</Text>
        <VStack className="items-end" spacing={1}>
          {!!target && <Text tone="muted" variant="detail">{target}</Text>}
          {shot.weight === null ? (
            <Text className="tabular-nums" variant="display">{formatCount(shot.pulses)}<Text variant="headline"> pulses</Text></Text>
          ) : <Text className="tabular-nums" variant="display">{tenths(shot.weight)} g</Text>}
        </VStack>
      </View>
      {weighed && (
        <ShotChart curve={weighed} seconds={seconds} target={shot.targetWeight / 10}
          weightShown={shot.weight !== null} />
      )}
      {weighed && samplesMissing(weighed, seconds) && (
        <Text tone="muted" variant="detail">Some samples are missing from this curve.</Text>
      )}
      {children}
    </Card>
  );
}
