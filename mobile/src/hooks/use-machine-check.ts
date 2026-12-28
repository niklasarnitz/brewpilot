import { useEffect, useRef, useState } from 'react';
import { Alert, AppState } from 'react-native';
import { router } from 'expo-router';
import {
  type decodeScaleAssignments, type DiagnosticEvent, type MachineCounters, machineCommands, readEvents,
} from '@/ble/machine-settings';
import { hasTwoGroups } from '@/ble/protocol';
import { supportsCommands, type Session } from '@/context/machine';
import { leaveGuard } from '@/hooks/use-leave-guard';
import { eventTitle, newEvents } from '@/lib/diagnostic-events';
import { type ActiveFaults, lastingCodes } from '@/lib/faults';

type Check = {
  faults: ActiveFaults;
  counters?: MachineCounters;
  assignments?: ReturnType<typeof decodeScaleAssignments>;
};

const unknown: Check = { faults: {} };
const checkMs = 8000;

// Reads what the status does not carry: lasting faults, the shots since cleaning and, with two groups, the scales.
// Failed reads keep the last values. A new error in the diagnostic history also opens a popup.
export function useMachineCheck(session: Session) {
  const { request, machineId, reconnecting, updating, snapshot } = session;
  const recent = useRef<{ machineId: string; events: DiagnosticEvent[] }>(null);
  const [observed, setObserved] = useState<{ machineId: string; check: Check }>();
  const twoGroups = hasTwoGroups(snapshot);
  const ready = !!snapshot && supportsCommands(session) && !reconnecting && !updating;
  useEffect(() => {
    if (!machineId || !ready) return;
    const commands = machineCommands(request);
    let stopped = false;
    let timer: ReturnType<typeof setTimeout>;

    const store = (part: (old: Check) => Partial<Check>) => {
      if (stopped) return;
      setObserved((old) => {
        const check = old?.machineId === machineId ? old.check : unknown;
        return { machineId, check: { ...check, ...part(check) } };
      });
    };

    const readState = async () => {
      const faults: Record<number, number> = {};
      for (const code of lastingCodes) {
        const total = await commands.total(code).catch(() => undefined);
        if (stopped) return;
        if (total) faults[code] = total.active;
      }
      store((old) => ({ faults: { ...old.faults, ...faults } }));
      const counters = await commands.counters().catch(() => undefined);
      if (counters) store(() => ({ counters }));
      if (stopped || !twoGroups) return;
      const assignments = await commands.scaleAssignments().catch(() => undefined);
      if (assignments) store(() => ({ assignments }));
    };

    const reportErrors = async () => {
      const previous = recent.current?.machineId === machineId ? recent.current.events : undefined;
      const events = await readEvents(commands);
      if (stopped) return;
      recent.current = { machineId, events };
      if (!previous) return;
      const errors = newEvents(previous, events).filter((event) => event.severity === 1);
      if (errors.length) {
        Alert.alert(errors.length === 1 ? 'Machine error' : 'Machine errors',
          [...new Set(errors.map((event) => eventTitle(event, twoGroups)))].join('\n'), [
            { text: 'Dismiss', style: 'cancel' },
            { text: 'Diagnostics', onPress: () => leaveGuard.leave(() => router.push('/settings/diagnostics', { withAnchor: true })) },
          ]);
      }
    };

    const check = async () => {
      try {
        if (AppState.currentState !== 'active') return;
        await readState();
        if (!stopped) await reportErrors();
      } catch {
        // The machine may be reconnecting. Keep the last observed journal.
      } finally {
        if (!stopped) timer = setTimeout(check, checkMs);
      }
    };

    void check();
    return () => { stopped = true; clearTimeout(timer); };
  }, [request, machineId, ready, twoGroups]);
  return observed && observed.machineId === machineId ? observed.check : unknown;
}
