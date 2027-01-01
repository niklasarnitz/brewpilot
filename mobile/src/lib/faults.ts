import type { MachineSettings } from '@/ble/machine-settings';
import { hasTwoGroups, type Snapshot } from '@/ble/protocol';
import type { Session } from '@/context/machine';
import { faultTitle } from '@/lib/diagnostic-events';

// Diagnostic codes that stay active as long as their fault lasts: storage, boiler probe and scale handoff.
// The status itself reports a long boiler fill, missing flow and a lost scale.
export const lastingCodes = [0, 1, 2, 3, 4, 5, 9, 15];

// Per code a bit for each setting, group or slot it affects.
export type ActiveFaults = Readonly<Record<number, number>>;

// Everything that is wrong with the machine right now.
export function currentFaults({ snapshot, settings, balance, active }: Readonly<{
  snapshot: Snapshot;
  settings?: Pick<MachineSettings, 'doseState'>;
  balance?: Pick<NonNullable<Session['balance']>, 'mode' | 'monitorLost' | 'groups'>;
  active: ActiveFaults;
}>) {
  const { groups, boilerFillWarning } = snapshot;
  const twoGroups = hasTwoGroups(snapshot);
  const faults: string[] = [];
  if (boilerFillWarning)
    faults.push('The boiler has been filling for 2 minutes. Check the water supply.');
  const dosesUnavailable = settings?.doseState === 'unavailable';
  if (dosesUnavailable)
    faults.push('Dose settings are temporarily unavailable. Continuous still works. Wait for the machine to recover.');
  if (groups.some((group) => group.cycle) && groups.some((group) => group.extracting && !group.cycle))
    faults.push('Cleaning and brewing are active at the same time.');
  groups.forEach((group, i) => {
    const name = twoGroups ? `Group ${i + 1}: ` : '';
    if (group.noFlow)
      faults.push(`${name}No flow detected for 15 seconds. Check the shot or press STOP on the machine.`);
    const scale = balance?.mode === 1 && !balance.monitorLost ? balance.groups[i] : undefined;
    if (group.extracting && scale?.phase === 'running' && scale.link !== 3)
      faults.push(`${name}Scale signal lost. Water keeps running. Watch the cup and press STOP on the machine.`);
  });
  for (const code of lastingCodes) {
    let contexts = active[code] ?? 0;
    if (code === 0 && dosesUnavailable) contexts &= ~1; // The line above already says it.
    // A failed save of the cleaning settings stays set until other values are saved, so it may be long over.
    if (code === 1) contexts &= ~(1 << 3);
    if (contexts) faults.push(`${faultTitle(code, contexts, twoGroups)}.`);
  }
  return faults;
}
