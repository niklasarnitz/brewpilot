import type { ReactNode } from 'react';
import { View } from 'react-native';
import { DoseName } from '@/components/dose-name';
import { ShotChart } from '@/components/shot-chart';
import { Card } from '@/components/ui/card';
import { Row, Rows } from '@/components/ui/row';
import { Text } from '@/components/ui/text';
import { shotDetails, tenths } from '@/lib/shot-format';
import { samplesMissing, weightsOf, type Sample, type Shot } from '@/lib/shots';

type Result = Pick<Shot, 'button' | 'duration' | 'weight' | 'targetWeight' | 'incomplete'>;

// A finished shot, on the Machine tab and in the history: time and weight, the chart if a scale weighed it, then
// the details from the machine's record.
export function ShotResult({ shot, name, record, curve, lead, close, children }: Readonly<{
  shot: Result;
  name: string;
  record?: Shot;
  curve?: Sample[];
  lead?: string; // In front of the name.
  close?: ReactNode;
  children?: ReactNode; // Below the chart.
}>) {
  const seconds = shot.duration / 10;
  // Without weights a curve would only show pulses climbing steadily.
  const weighed = curve && weightsOf(curve).length ? curve : undefined;
  return (
    <>
      <Card className="gap-3">
        <View className="flex-row items-center justify-between gap-3">
          <View className="flex-1 flex-row flex-wrap items-center gap-2">
            {!!lead && <Text variant="detail" tone="muted">{lead}</Text>}
            <DoseName button={shot.button} name={name} variant="detail" tone="muted" />
          </View>
          {close}
        </View>
        <View className="flex-row flex-wrap items-end justify-between gap-3">
          <Text variant="display" className="tabular-nums">{shot.incomplete ? '≥ ' : ''}{tenths(shot.duration)} s</Text>
          <View className="items-end gap-1">
            {!!shot.targetWeight && <Text variant="detail" tone="muted">Target {tenths(shot.targetWeight)} g</Text>}
            {shot.weight !== null && <Text variant="display" className="tabular-nums">{tenths(shot.weight)} g</Text>}
          </View>
        </View>
        {weighed && (
          <ShotChart curve={weighed} seconds={seconds} target={shot.targetWeight / 10}
            final={shot.weight === null ? undefined : shot.weight / 10} />
        )}
        {weighed && samplesMissing(weighed, seconds) && (
          <Text variant="detail" tone="muted">Some samples are missing from this curve.</Text>
        )}
        {children}
      </Card>
      {record && (
        <Card className="py-2.5">
          <Rows>
            {shotDetails(record).map(([label, value]) => <Row key={label} label={label} value={value} />)}
          </Rows>
        </Card>
      )}
    </>
  );
}
