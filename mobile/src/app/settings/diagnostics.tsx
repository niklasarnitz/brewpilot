import { use, useEffect, useState } from 'react';
import { View } from 'react-native';
import {
  type DiagnosticEvent, type MachineCommands, type MachineHealth, diagnosticCodes, diagnosticSources,
  machineCommands, readEvents,
} from '@/ble/machine-settings';
import { Choice, CommandPage, type CommandForm } from '@/components/machine/command-page';
import { confirmChange } from '@/lib/confirm-change';
import { ExportDiagnostics } from '@/components/machine/export-diagnostics';
import { Action } from '@/components/ui/action';
import { Card } from '@/components/ui/card';
import { Text } from '@/components/ui/text';
import { MachineContext } from '@/context/machine';
import { eventKey, eventTitle, stampLabel } from '@/lib/diagnostic-events';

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
      {data.health ? <Health health={data.health} /> : <Text tone="error">Machine health is unavailable.</Text>}
      <Journal events={data.events} />
      <Totals readVersion={readVersion} />
      <Action label="Clear diagnostic history" off={blocked || !data.events}
        run={() => confirmChange('Clear diagnostic history?',
          'This clears stored events and counts. Current faults remain active; live logs are unchanged.',
          'Clear history', () => run((commands) => commands.clearDiagnostics()))} />
    </>
  );
}

function Health({ health }: Readonly<{ health: MachineHealth }>) {
  const { snapshot } = use(MachineContext)!;
  const { storage, probe, flow } = health;
  const rows = [
    ['Firmware', health.firmware], ['PCB', health.board], ['Uptime', `${health.uptimeSeconds} s`],
    ['Boot', health.boot], ['Reset reason', health.resetReason],
    ['Free / minimum heap', `${health.freeHeap} / ${health.minimumHeap} B`],
    ['Loop / max work', `${health.loopUs} / ${health.maxLoopUs} µs`],
    ['Wi-Fi signal', health.rssi ? `${health.rssi} dBm` : 'Not connected'],
    ['NVS entries', storage ? `${storage.used} used · ${storage.free} free · ${storage.total} total` : 'Unavailable'],
    ['Boiler probe', probe ? `Raw ${probe.raw} · status ${probe.status}` : 'Not sampled'],
    ...flow.flatMap((item, i) => snapshot?.groups[i]?.enabled
      ? [[`Group ${i + 1} flow`, `${item.pulses} pulses · sample ${item.sampleMs} ms · last edge ${item.lastEdgeMs} ms`]] : []),
  ];
  return (
    <Card className="gap-3">
      <Text variant="headline">Machine health</Text>
      {rows.map(([label, value]) => (
        <View key={label} className="flex-row items-start gap-3">
          <Text variant="detail" tone="muted" className="flex-1">{label}</Text>
          <Text variant="detail" selectable className="flex-1 text-right">{value}</Text>
        </View>
      ))}
    </Card>
  );
}

function Journal({ events }: Readonly<{ events?: DiagnosticEvent[] }>) {
  const [severity, setSeverity] = useState(0);
  const [source, setSource] = useState(0);
  const shown = events?.filter((event) => (!severity || severity - 1 === event.severity) && (!source || source - 1 === event.source));
  // The journal can contain identical records. Distinguish only those duplicates by occurrence.
  const occurrences = new Map<string, number>();
  return (
    <Card className="gap-3">
      <Text variant="headline">Diagnostic history</Text>
      <Choice label="Severity" options={['All', 'Warnings', 'Errors']} value={severity} onChange={setSeverity} />
      <Choice label="Subsystem" options={['All', ...diagnosticSources]} value={source} onChange={setSource} />
      {!shown?.length && <Text tone="muted">{events ? 'No matching warnings or errors.' : 'Diagnostic history is unavailable.'}</Text>}
      {shown?.toReversed().map((event) => {
        const key = eventKey(event);
        const count = occurrences.get(key) ?? 0;
        occurrences.set(key, count + 1);
        return (
          <View key={`${key}:${count}`} className="gap-1 border-t-hairline border-line pt-3">
            <Text tone={event.severity ? 'error' : 'text'}>{eventTitle(event)}</Text>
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
  const { request, machineId, transport, reconnecting } = use(MachineContext)!;
  const [code, setCode] = useState(0);
  const [result, setResult] = useState<{
    code: number; readVersion: number; request: typeof request;
    total?: Awaited<ReturnType<MachineCommands['total']>>;
  }>();
  useEffect(() => {
    if (!machineId || !transport || reconnecting) return;
    let active = true;
    const current = { code, readVersion, request };
    void machineCommands(request).total(code).then(
      (total) => { if (active) setResult({ ...current, total }); },
      () => { if (active) setResult(current); },
    );
    return () => { active = false; };
  }, [request, machineId, transport, reconnecting, code, readVersion]);
  const current = result?.code === code && result.readVersion === readVersion && result.request === request ? result : undefined;
  const total = current?.total;
  return (
    <Card className="gap-3">
      <Text variant="headline">Occurrences by code</Text>
      <Choice label="Diagnostic code" options={diagnosticCodes} value={code} onChange={setCode} />
      {total ? (
        <>
          <Text>{total.count} occurrences{total.active ? ' · Active now' : ''}</Text>
          {!!total.count && <Text variant="detail" tone="muted">First: {stampLabel(total.first)}{`\n`}Last: {stampLabel(total.last)}</Text>}
        </>
      ) : <Text variant="detail" tone="muted">{current ? 'Count unavailable. Refresh to retry.' : 'Reading count…'}</Text>}
    </Card>
  );
}
