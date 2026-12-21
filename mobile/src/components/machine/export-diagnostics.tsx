import { use, useEffect, useRef, useState } from 'react';
import { Alert, Share } from 'react-native';
import { machineCommands, readDiagnosticTotals, readEvents } from '@/ble/machine-settings';
import { Action } from '@/components/ui/action';
import { MachineContext, supportsCommands } from '@/context/machine';
import { diagnosticReport } from '@/lib/diagnostic-report';

export function ExportDiagnostics({ off }: Readonly<{ off?: boolean }>) {
  const session = use(MachineContext)!;
  const [sharing, setSharing] = useState<{ machineId: typeof session.machineId }>();
  const active = useRef<typeof sharing>(undefined);
  const latest = useRef(session);
  useEffect(() => { latest.current = session; }, [session]);
  useEffect(() => () => { active.current = undefined; }, [session.machineId]);

  async function share() {
    if (active.current) return;
    const owner = { machineId: session.machineId };
    active.current = owner;
    setSharing(owner);
    try {
      const commands = session.machineId && supportsCommands(session) ? machineCommands(session.request) : undefined;
      const settings = await commands?.settings().catch(() => undefined);
      const health = await commands?.health().catch(() => undefined);
      const counters = await commands?.counters().catch(() => undefined);
      const events = commands && await readEvents(commands).catch(() => undefined);
      const totals = commands && await readDiagnosticTotals(commands);
      const { machineId, board, snapshot, wash, dosing, balance, mqtt, lines, hasLogs } = latest.current;
      if (active.current !== owner || machineId !== owner.machineId) return;
      await Share.share({
        title: 'BrewPilot diagnostic report',
        message: diagnosticReport({
          board, snapshot, wash, dosing, balance, mqtt, settings, health, counters, events, totals,
          lines: hasLogs || lines.length ? lines : undefined,
          legacy: !!board && board.protocol < 3 && !commands,
        }),
      });
    } catch {
      if (active.current === owner) Alert.alert('Could not share the report', 'Try exporting again.');
    } finally {
      if (active.current === owner) active.current = undefined;
      setSharing((current) => current === owner ? undefined : current);
    }
  }

  const preparing = !!sharing && sharing.machineId === session.machineId;
  return <Action label={preparing ? 'Preparing report…' : 'Export report'} off={off || preparing || session.reconnecting} run={() => void share()} />;
}
