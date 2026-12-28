import { hasTwoGroups, type Snapshot } from '@/ble/protocol';
import type { Session } from '@/context/machine';

// What the keypad programs: "Off", "Hot water" or a group's dose.
function programmingTarget(snapshot: Snapshot) {
  const { programming } = snapshot;
  return programming.startsWith('Group') && !hasTwoGroups(snapshot) ? 'Dose' : programming;
}

export function activitiesFor(snapshot: Snapshot) {
  const { groups, tea, filling, programming } = snapshot;
  return [
    groups.some((g) => g.taring) && 'Taring',
    groups.some((g) => g.settling) && 'Settling',
    groups.some((g) => g.extracting && !g.cycle) && 'Extracting',
    groups.some((g) => g.cycle) && 'Backflushing',
    tea && 'Dispensing hot water',
    filling && 'Filling boiler',
    programming !== 'Off' && `Programming ${programmingTarget(snapshot).toLowerCase()}`,
  ].filter(Boolean);
}

// Settings change only while the machine is live and doing nothing.
export function isBusy({ snapshot, updating, reconnecting }: Session) {
  return (
    !snapshot || reconnecting || snapshot.pump || activitiesFor(snapshot).length > 0 || !!updating
  );
}

// Program by weight reserves the machine from opening its page. Until a dose key is pressed the machine does nothing
// else, but takes no changes either.
export function isProgramOpen({ balance }: Session) {
  if (balance?.monitorLost) return false;
  return balance?.programState === 'open' || balance?.programState === 'armed';
}

const idleHint = 'Available when the machine is idle';

// Why the machine takes no changes now. Every page shows it the same way.
export function writeBlock({ online, updating = false, busy, programOpen = false, writing = false, reading = false }: {
  online: boolean; updating?: boolean; busy: boolean; programOpen?: boolean; writing?: boolean; reading?: boolean;
}) {
  if (!online) return 'Waiting for the machine connection…';
  if (updating) return 'Available when the firmware update is finished';
  if (busy) return idleHint;
  if (programOpen) return 'Available when Program by weight is closed';
  if (writing) return 'Wait for the current change to finish.';
  return reading ? 'Reading machine values…' : undefined;
}
