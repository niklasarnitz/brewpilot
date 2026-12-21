import { use, useEffect, useRef } from 'react';
import { Alert, AppState } from 'react-native';
import { router } from 'expo-router';
import { type DiagnosticEvent, type MachineCommands, machineCommands, readEvents } from '@/ble/machine-settings';
import { MachineContext, supportsCommands } from '@/context/machine';
import { eventKey, eventTitle, newEvents } from '@/lib/diagnostic-events';

async function changedEvents(commands: MachineCommands, previous: DiagnosticEvent[] | undefined) {
  const first = await commands.event(0);
  if (first.count <= 1) return first.event ? [first.event] : [];
  const latest = await commands.event(first.count - 1);
  const last = previous?.at(-1);
  return previous?.length === latest.count && last && latest.event && eventKey(last) === eventKey(latest.event)
    ? previous : readEvents(commands);
}

export function DiagnosticAlerts() {
  const session = use(MachineContext)!;
  const { request, machineId, transport, reconnecting, updating } = session;
  const recent = useRef<{ machineId: string; events: DiagnosticEvent[] }>(null);
  const ready = !!transport && !reconnecting && !updating && supportsCommands(session);
  useEffect(() => {
    if (!machineId || !ready) return;
    const commands = machineCommands(request);
    let stopped = false;
    let timer: ReturnType<typeof setTimeout>;

    const check = async () => {
      try {
        if (AppState.currentState !== 'active') return;
        const previous = recent.current?.machineId === machineId ? recent.current.events : undefined;
        const events = await changedEvents(commands, previous);
        if (stopped || events === previous) return;
        recent.current = { machineId, events };
        if (!previous) return;
        const errors = newEvents(previous, events).filter((event) => event.severity === 1);
        if (errors.length) {
          Alert.alert(errors.length === 1 ? 'Machine error' : 'Machine errors',
            [...new Set(errors.map(eventTitle))].join('\n'), [
              { text: 'Dismiss', style: 'cancel' },
              { text: 'Diagnostics', onPress: () => router.push('/settings/diagnostics', { withAnchor: true }) },
            ]);
        }
      } catch {
        // The connection may be switching transports. Keep the last observed journal.
      } finally {
        if (!stopped) timer = setTimeout(check, 8000);
      }
    };

    void check();
    return () => { stopped = true; clearTimeout(timer); };
  }, [request, machineId, ready]);
  return null;
}
