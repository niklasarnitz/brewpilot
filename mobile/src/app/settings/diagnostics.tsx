import { useCallback, useState } from 'react';
import { View } from 'react-native';
import {
  type DiagnosticEvent, diagnosticSources, type MachineCommands, type MachineHealth, readEvents,
} from '@/ble/machine-settings';
import { hasTwoGroups } from '@/ble/protocol';
import { type CommandForm, CommandPage } from '@/components/machine/command-page';
import { ExportDiagnostics } from '@/components/machine/export-diagnostics';
import { Card } from '@/components/ui/card';
import { Filter } from '@/components/ui/choice';
import { Column } from '@/components/ui/column';
import { Notice } from '@/components/ui/notice';
import { LinkRow, Row, Rows } from '@/components/ui/row';
import { Text } from '@/components/ui/text';
import { WriteAction } from '@/components/ui/write-action';
import { useSession } from '@/context/machine';
import { eventKey, eventTitle, flowLabel, stampLabel } from '@/lib/diagnostic-events';
import { formatCount, formatDuration } from '@/lib/format';

const kilobytes = (bytes: number) => formatCount(Math.round(bytes / 1024));

async function load(commands: MachineCommands) {
  const health = await commands.health().catch(() => undefined);
  const events = await readEvents(commands).catch(() => undefined);
  return { health, events };
}

export default function Diagnostics() {
  const { check } = useSession();
  return (
    <CommandPage content={DiagnosticContent} load={load} offline={<><Links /><ExportDiagnostics /></>}
      reloadOn={check.additions} />
  );
}

function Links() {
  return (
    <Card className="py-0.5">
      <Rows>
        <LinkRow href="/settings/logs" label="Live logs" />
        <LinkRow href="/settings/fault-totals" label="Fault totals" />
      </Rows>
    </Card>
  );
}

function DiagnosticContent({ data, blocked, run }: CommandForm<Awaited<ReturnType<typeof load>>>) {
  const clear = useCallback(() => run((commands) => commands.clearDiagnostics()), [run]);
  return (
    <>
      {data.health ? <Health health={data.health} /> : <Notice message="Machine health is unavailable." />}
      <Links />
      <Journal events={data.events} />
      <ExportDiagnostics />
      <WriteAction
        confirm={{
          title: 'Clear diagnostic history?',
          message: 'This clears stored events and counts. Current faults remain active; live logs are unchanged.',
          label: 'Clear history',
        }}
        destructive label="Clear diagnostic history" off={blocked || !data.events} waiting="Clearing…" write={clear} />
    </>
  );
}

function Health({ health }: Readonly<{ health: MachineHealth }>) {
  const { snapshot } = useSession();
  const { storage, probe, flow } = health;
  const twoGroups = hasTwoGroups(snapshot);
  const rows: [string, number | string][] = [
    ['Uptime', formatDuration(health.uptimeSeconds)],
    ['Pump', snapshot?.pump ? 'Running' : 'Off'], ['Boot', health.boot], ['Reset reason', health.resetReason],
    ['Free / minimum heap', `${kilobytes(health.freeHeap)} / ${kilobytes(health.minimumHeap)} KB`],
    ['Loop / max work', `${formatCount(health.loopUs)} / ${formatCount(health.maxLoopUs)} µs`],
    ['Wi-Fi signal', health.rssi ? `${health.rssi} dBm` : 'Not connected'],
    ['NVS entries', storage ? `${storage.used} used · ${storage.free} free` : 'Unavailable'],
    ['Boiler probe', probe ? `Raw ${probe.raw} · status ${probe.status}` : 'Not sampled'],
    ...flow.flatMap<[string, string]>((item, i) => snapshot?.groups[i]?.enabled
      ? [[twoGroups ? `Flow meter, group ${i + 1}` : 'Flow meter', flowLabel(item)]] : []),
  ];
  return (
    <Card className="gap-1 pb-2">
      <Text variant="headline">Machine health</Text>
      <Rows>
        {rows.map(([label, value]) => <Row key={label} label={label} value={value} />)}
      </Rows>
    </Card>
  );
}

function Journal({ events }: Readonly<{ events?: DiagnosticEvent[] }>) {
  const twoGroups = hasTwoGroups(useSession().snapshot);
  const [severity, setSeverity] = useState(0);
  const [source, setSource] = useState(0);
  const shown = events?.filter((event) => (!severity || severity - 1 === event.severity) && (!source || source - 1 === event.source));
  // The journal can contain identical records. Distinguish only those duplicates by occurrence.
  const occurrences = new Map<string, number>();
  return (
    <Card className="gap-3">
      <Text variant="headline">Diagnostic history</Text>
      <View className="flex-row flex-wrap gap-3">
        <Filter label="Severity" onChange={setSeverity} options={['All', 'Warnings', 'Errors']} value={severity} />
        <Filter label="Subsystem" onChange={setSource} options={['All', ...diagnosticSources]} value={source} />
      </View>
      {!shown?.length && <Text tone="muted">{events ? 'No matching warnings or errors.' : 'Diagnostic history is unavailable.'}</Text>}
      <Column>
        {shown?.toReversed().map((event) => {
          const key = eventKey(event);
          const count = occurrences.get(key) ?? 0;
          occurrences.set(key, count + 1);
          return (
            <View key={`${key}:${count}`} className="gap-1 border-t-hairline border-line pt-3">
              <Text tone={event.severity ? 'error' : 'text'}>{eventTitle(event, twoGroups)}</Text>
              <Text tone="muted" variant="detail">
                {event.severity ? 'Error' : 'Warning'} · {diagnosticSources[event.source] ?? 'Machine'} · {stampLabel(event.at)}
              </Text>
              <Text tone="muted" variant="detail">Measurement {event.measurement}{event.firmware ? ` · ${event.firmware}` : ''}</Text>
            </View>
          );
        })}
      </Column>
    </Card>
  );
}
