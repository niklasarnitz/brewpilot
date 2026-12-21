import { use, useEffect, useRef, useState } from 'react';
import { Alert, AppState, View } from 'react-native';
import { router } from 'expo-router';
import { type DiagnosticEvent, type MachineCommands, machineCommands, readEvents } from '@/ble/machine-settings';
import { MachineContext, supportsCommands } from '@/context/machine';
import { Text } from '@/components/ui/text';
import { eventKey, eventTitle, newEvents, settingsFaults } from '@/lib/diagnostic-events';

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
  const [observed, setObserved] = useState<{ machineId: string; mask?: number; events?: DiagnosticEvent[] }>();
  const ready = !!transport && !reconnecting && !updating && supportsCommands(session);
  useEffect(() => {
    if (!machineId || !ready) return;
    const commands = machineCommands(request);
    let stopped = false;
    let timer: ReturnType<typeof setTimeout>;

    const check = async () => {
      try {
        if (AppState.currentState !== 'active') return;
        const total = await commands.total(0).catch(() => undefined);
        if (stopped) return;
        if (total) setObserved((old) => ({ events: old?.machineId === machineId ? old?.events : undefined, machineId, mask: total.active }));
        const previous = recent.current?.machineId === machineId ? recent.current.events : undefined;
        const events = await changedEvents(commands, previous);
        if (stopped || events === previous) return;
        recent.current = { machineId, events };
        setObserved((old) => ({ mask: old?.machineId === machineId ? old?.mask : undefined, machineId, events }));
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
  const state = observed?.machineId === machineId ? observed : undefined;
  const { current, recorded } = settingsFaults(state?.mask ?? 0, state?.events);
  if (!current.length && !recorded.length) return null;
  return (
    <View accessibilityLiveRegion="polite" className="gap-1 bg-card px-4 py-2.5 ios:px-5">
      {!!current.length && <Text variant="detail" tone="error">Unreadable machine settings: {current.join(', ')}.</Text>}
      {!!recorded.length && <Text variant="detail" tone="muted">Stored settings read errors: {recorded.join(', ')}. See Diagnostics.</Text>}
    </View>
  );
}
