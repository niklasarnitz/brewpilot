import type { Snapshot } from '@/ble/protocol';
import type { Session } from '@/context/machine';

export function activitiesFor({ groups, tea, filling, programming }: Snapshot) {
  return [
    groups.some((g) => g.taring) && 'Taring',
    groups.some((g) => g.settling) && 'Settling',
    groups.some((g) => g.extracting && !g.cycle) && 'Extracting',
    groups.some((g) => g.cycle) && 'Backflushing',
    tea && 'Dispensing water',
    filling && 'Filling boiler',
    programming !== 'Off' && `Programming ${programming.toLowerCase()}`,
  ].filter(Boolean);
}

// Settings change only while the machine is live and doing nothing.
export function isBusy({ snapshot, updating, reconnecting }: Session) {
  return (
    !snapshot || reconnecting || snapshot.pump || activitiesFor(snapshot).length > 0 || !!updating
  );
}
