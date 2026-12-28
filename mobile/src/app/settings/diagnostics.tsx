import { use, useEffect, useState } from 'react';
import { View } from 'react-native';
import {
  type DiagnosticEvent, type MachineCommands, type MachineHealth, diagnosticCodes, diagnosticSources,
  machineCommands, readEvents,
} from '@/ble/machine-settings';
import { hasTwoGroups } from '@/ble/protocol';
import { CommandPage, type CommandForm } from '@/components/machine/command-page';
import { ExportDiagnostics } from '@/components/machine/export-diagnostics';
import { Card } from '@/components/ui/card';
import { Choice, Filter } from '@/components/ui/choice';
import { Notice } from '@/components/ui/notice';
import { Row, Rows } from '@/components/ui/row';
import { Text } from '@/components/ui/text';
import { WriteAction } from '@/components/ui/write-action';
import { MachineContext } from '@/context/machine';
import { eventKey, eventTitle, flowLabel, stampLabel } from '@/lib/diagnostic-events';
import { formatCount, formatDuration } from '@/lib/format';

const kilobytes = (bytes: number) => formatCount(Math.round(bytes / 1024));

async function load(commands: MachineCommands) {
  const health = await commands.health().catch(() => undefined);
  const events = await readEvents(commands).catch(() => undefined);
  return { health, events };
}

export default function Diagnostics() {
  return <CommandPage load={load} content={DiagnosticContent} />;
}

function DiagnosticContent({ data, blocked, run, readVersion }: CommandForm<Awaited<ReturnType<typeof load>>>) {
  return (
    <>
      <ExportDiagnostics />
      {data.health ? <Health health={data.health} /> : <Notice message="Machine health is unavailable." />}
      <Journal events={data.events} />
      <Totals readVersion={readVersion} />
      <WriteAction destructive label="Clear diagnostic history" waiting="Clearing…" off={blocked || !data.events}
        confirm={{
          title: 'Clear diagnostic history?',
          message: 'This clears stored events and counts. Current faults remain active; live logs are unchanged.',
          label: 'Clear history',
        }}
        write={() => run((commands) => commands.clearDiagnostics())} />
    </>
  );
}

function Health({ health }: Readonly<{ health: MachineHealth }>) {
  const { snapshot } = use(MachineContext)!;
  const { storage, probe, flow } = health;
  const twoGroups = hasTwoGroups(snapshot);
  const rows: [string, string | number][] = [
    ['Firmware', health.firmware], ['PCB', health.board], ['Uptime', formatDuration(health.uptimeSeconds)],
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
  const twoGroups = hasTwoGroups(use(MachineContext)!.snapshot);
  const [severity, setSeverity] = useState(0);
  const [source, setSource] = useState(0);
  const shown = events?.filter((event) => (!severity || severity - 1 === event.severity) && (!source || source - 1 === event.source));
  // The journal can contain identical records. Distinguish only those duplicates by occurrence.
  const occurrences = new Map<string, number>();
  return (
    <Card className="gap-3">
      <Text variant="headline">Diagnostic history</Text>
      <View className="flex-row flex-wrap gap-3">
        <Filter label="Severity" options={['All', 'Warnings', 'Errors']} value={severity} onChange={setSeverity} />
        <Filter label="Subsystem" options={['All', ...diagnosticSources]} value={source} onChange={setSource} />
      </View>
      {!shown?.length && <Text tone="muted">{events ? 'No matching warnings or errors.' : 'Diagnostic history is unavailable.'}</Text>}
      {shown?.toReversed().map((event) => {
        const key = eventKey(event);
        const count = occurrences.get(key) ?? 0;
        occurrences.set(key, count + 1);
        return (
          <View key={`${key}:${count}`} className="gap-1 border-t-hairline border-line pt-3">
            <Text tone={event.severity ? 'error' : 'text'}>{eventTitle(event, twoGroups)}</Text>
            <Text variant="detail" tone="muted">
              {event.severity ? 'Error' : 'Warning'} · {diagnosticSources[event.source] ?? 'Machine'} · {stampLabel(event.at)}
            </Text>
            <Text variant="detail" tone="muted">Measurement {event.measurement}{event.firmware ? ` · ${event.firmware}` : ''}</Text>
          </View>
        );
      })}
    </Card>
  );
}

function Totals({ readVersion }: Readonly<{ readVersion: number }>) {
  const { request, machineId, connected, reconnecting } = use(MachineContext)!;
  const [code, setCode] = useState(0);
  const [result, setResult] = useState<{
    code: number; readVersion: number; request: typeof request;
    total?: Awaited<ReturnType<MachineCommands['total']>>;
  }>();
  useEffect(() => {
    if (!machineId || !connected || reconnecting) return;
    let active = true;
    const current = { code, readVersion, request };
    void machineCommands(request).total(code).then(
      (total) => { if (active) setResult({ ...current, total }); },
      () => { if (active) setResult(current); },
    );
    return () => { active = false; };
  }, [request, machineId, connected, reconnecting, code, readVersion]);
  const current = result?.code === code && result.readVersion === readVersion && result.request === request ? result : undefined;
  const total = current?.total;
  return (
    <Card className="gap-3">
      <Text variant="headline">Occurrences by code</Text>
      <Choice label="Diagnostic code" options={diagnosticCodes} value={code} onChange={setCode} />
      {total ? (
        <>
          <Text>{formatCount(total.count)} {total.count === 1 ? 'occurrence' : 'occurrences'}{total.active ? ' · Active now' : ''}</Text>
          {!!total.count && <Text variant="detail" tone="muted">First: {stampLabel(total.first)}{`\n`}Last: {stampLabel(total.last)}</Text>}
        </>
      ) : <Text variant="detail" tone="muted">{current ? 'Count unavailable. Pull down to try again.' : 'Reading count…'}</Text>}
    </Card>
  );
}
