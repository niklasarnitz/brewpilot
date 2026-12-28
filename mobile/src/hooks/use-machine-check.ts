import { router } from 'expo-router';
import { useCallback, useEffect, useRef, useState } from 'react';
import { Alert, AppState } from 'react-native';
import { type DiagnosticEvent, machineCommands } from '@/ble/machine-settings';
import { hasTwoGroups } from '@/ble/protocol';
import { type Session, supportsCommands } from '@/context/machine';
import { leaveGuard } from '@/hooks/use-leave-guard';
import { groupsInUse } from '@/lib/activities';
import { eventTitle } from '@/lib/diagnostic-events';
import { type CheckedState, machineCheck } from '@/lib/machine-check';

const unknown: CheckedState = { faults: {} };

function reportErrors(added: readonly DiagnosticEvent[], twoGroups: boolean) {
  const errors = added.filter((event) => event.severity === 1);
  if (errors.length === 0) return;
  Alert.alert(errors.length === 1 ? 'Machine error' : 'Machine errors',
    [...new Set(errors.map((event) => eventTitle(event, twoGroups)))].join('\n'), [
      { text: 'Dismiss', style: 'cancel' },
      { text: 'Diagnostics', onPress: () => leaveGuard.leave(() => router.push('/settings/diagnostics', { withAnchor: true })) },
    ]);
}

// Keeps the last values while reconnecting. A new error in the diagnostic history also opens a popup.
export function useMachineCheck(session: Session) {
  const { request, machineId, reconnecting, updating, snapshot, balance, nameRead } = session;
  const recent = useRef<{ events: DiagnosticEvent[]; machineId: string }>(null);
  const running = useRef<ReturnType<typeof machineCheck>>(undefined);
  const [observed, setObserved] = useState<{ machineId: string; state: CheckedState }>();
  // Pages that show the diagnostic history read it again when this changes.
  const [additions, setAdditions] = useState(0);
  const twoGroups = hasTwoGroups(snapshot);
  const ready = !!snapshot && supportsCommands(session) && !reconnecting && !updating;
  // Call it after a change, so that the Machine tab does not show the old state until the next run.
  const recheck = useCallback(() => running.current?.recheck(), []);

  // The end of a shot or backflush changes the shots since cleaning, and a failed one may have left an error.
  const inUse = groupsInUse(snapshot?.groups, balance);
  const before = useRef(inUse);
  useEffect(() => {
    if (before.current & ~inUse) recheck();
    before.current = inUse;
  }, [inUse, recheck]);

  useEffect(() => {
    const subscription = AppState.addEventListener('change', (state) => { if (state === 'active') recheck(); });
    return () => subscription.remove();
  }, [recheck]);

  useEffect(() => {
    if (!machineId || !ready) return;
    const commands = machineCommands(request);
    // Settings and the name page read it again.
    void commands.machineName().then(nameRead, () => {});
    const check = machineCheck({
      commands,
      twoGroups,
      previous: recent.current?.machineId === machineId ? recent.current.events : undefined,
      awake: () => AppState.currentState === 'active',
      onEvents(events, added) {
        recent.current = { machineId, events };
        if (added.length > 0) setAdditions((count) => count + 1);
        reportErrors(added, twoGroups);
      },
      onState: (part) => setObserved((old) => {
        const state = old?.machineId === machineId ? old.state : unknown;
        return { machineId, state: { ...state, ...part, faults: { ...state.faults, ...part.faults } } };
      }),
    });
    running.current = check;
    return () => {
      check.stop();
      running.current = undefined;
    };
  }, [request, machineId, ready, twoGroups, nameRead]);
  return { ...(observed && observed.machineId === machineId ? observed.state : unknown), additions, recheck };
}
