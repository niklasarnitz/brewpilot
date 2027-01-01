import { use, useEffect, useRef, useState } from 'react';
import { Alert, AppState, View } from 'react-native';
import { router } from 'expo-router';
import { type DiagnosticEvent, machineCommands, readEvents } from '@/ble/machine-settings';
import { hasTwoGroups } from '@/ble/protocol';
import { MachineContext, supportsCommands } from '@/context/machine';
import { Text } from '@/components/ui/text';
import { leaveGuard } from '@/hooks/use-leave-guard';
import { eventTitle, newEvents, settingsFaults } from '@/lib/diagnostic-events';

export function DiagnosticAlerts() {
  const session = use(MachineContext)!;
  const { request, machineId, reconnecting, updating } = session;
  const recent = useRef<{ machineId: string; events: DiagnosticEvent[] }>(null);
  const [observed, setObserved] = useState<{ machineId: string; mask?: number; events?: DiagnosticEvent[] }>();
  const twoGroups = hasTwoGroups(session.snapshot);
  const ready = supportsCommands(session) && !reconnecting && !updating;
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
        const events = await readEvents(commands);
        if (stopped) return;
        recent.current = { machineId, events };
        setObserved((old) => ({ mask: old?.machineId === machineId ? old?.mask : undefined, machineId, events }));
        if (!previous) return;
        const errors = newEvents(previous, events).filter((event) => event.severity === 1);
        if (errors.length) {
          Alert.alert(errors.length === 1 ? 'Machine error' : 'Machine errors',
            [...new Set(errors.map((event) => eventTitle(event, twoGroups)))].join('\n'), [
              { text: 'Dismiss', style: 'cancel' },
              { text: 'Diagnostics', onPress: () => leaveGuard.leave(() => router.push('/settings/diagnostics', { withAnchor: true })) },
            ]);
        }
      } catch {
        // The machine may be reconnecting. Keep the last observed journal.
      } finally {
        if (!stopped) timer = setTimeout(check, 8000);
      }
    };

    void check();
    return () => { stopped = true; clearTimeout(timer); };
  }, [request, machineId, ready, twoGroups]);
  const state = observed?.machineId === machineId ? observed : undefined;
  const { current, recorded } = settingsFaults(state?.mask ?? 0, twoGroups, state?.events);
  if (!current.length && !recorded.length) return null;
  return (
    <View accessibilityLiveRegion="polite" className="gap-1 bg-card px-4 py-2.5 ios:px-5">
      {!!current.length && <Text variant="detail" tone="error">Unreadable machine settings: {current.join(', ')}.</Text>}
      {!!recorded.length && <Text variant="detail" tone="muted">Stored settings read errors: {recorded.join(', ')}. See Diagnostics.</Text>}
    </View>
  );
}
