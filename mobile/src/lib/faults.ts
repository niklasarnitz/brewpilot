import type { MachineSettings } from '@/ble/machine-settings';
import { hasTwoGroups, type Snapshot } from '@/ble/protocol';
import type { Session } from '@/context/machine';
import { activeContexts, faultTitle } from '@/lib/diagnostic-events';
import { dosesUnavailable } from '@/lib/doses';

// Diagnostic codes that stay active as long as their fault lasts: storage, boiler probe and scale handoff.
// The status itself reports a long boiler fill, missing flow and a lost scale.
export const lastingCodes = [0, 1, 2, 3, 4, 5, 9, 15];

// Per code a bit for each setting, group or slot it affects.
export type ActiveFaults = Readonly<Record<number, number>>;

// Everything that is wrong with the machine right now.
export function currentFaults({ snapshot, settings, balance, active }: Readonly<{
  active: ActiveFaults;
  balance?: Pick<NonNullable<Session['balance']>, 'groups' | 'mode' | 'monitorLost'>;
  settings?: Pick<MachineSettings, 'doseState'>;
  snapshot: Snapshot;
}>) {
  const { groups, boilerFillWarning } = snapshot;
  const twoGroups = hasTwoGroups(snapshot);
  const faults: string[] = [];
  if (boilerFillWarning)
    faults.push('The boiler has been filling for 2 minutes. Check the water supply.');
  const unavailable = settings?.doseState === 'unavailable';
  if (unavailable)
    faults.push(`${dosesUnavailable}.`);
  if (groups.some((group) => group.cycle) && groups.some((group) => group.extracting && !group.cycle))
    faults.push('Cleaning and brewing are active at the same time.');
  for (const [i, group] of groups.entries()) {
    const name = twoGroups ? `Group ${i + 1}: ` : '';
    if (group.noFlow)
      faults.push(`${name}No flow detected for 15 seconds. Check the shot or press STOP on the machine.`);
    const scale = balance?.mode === 1 && !balance.monitorLost ? balance.groups[i] : undefined;
    if (group.extracting && scale?.phase === 'running' && scale.link !== 3)
      faults.push(`${name}Scale signal lost. Water keeps running. Watch the cup and press STOP on the machine.`);
  }
  for (const code of lastingCodes) {
    let contexts = activeContexts(code, active[code] ?? 0);
    if (code === 0 && unavailable) contexts &= ~1; // The line above already says it.
    if (contexts) faults.push(`${faultTitle(code, contexts)}.`);
  }
  return faults;
}
