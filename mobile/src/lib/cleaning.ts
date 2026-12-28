import type { MachineCounters } from '@/ble/machine-settings';
import { hasTwoGroups, type Snapshot } from '@/ble/protocol';
import { formatCount } from '@/lib/format';

// One line for each group whose cleaning is due. The machine decides that, so an unknown count is not due.
export function cleaningDue(snapshot: Pick<Snapshot, 'groups'>, counters?: Pick<MachineCounters, 'reminders' | 'sinceCleaning'>) {
  if (!counters) return [];
  return snapshot.groups.flatMap(({ enabled }, i) => {
    if (!enabled || !counters.reminders[i]) return [];
    const count = counters.sinceCleaning[i];
    const shots = `${formatCount(count)} ${count === 1n ? 'shot' : 'shots'} since the last backflush`;
    return [hasTwoGroups(snapshot) ? `Group ${i + 1} · ${shots}` : shots];
  });
}
