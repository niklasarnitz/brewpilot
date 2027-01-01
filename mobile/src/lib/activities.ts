import { hasTwoGroups, type Snapshot } from '@/ble/protocol';
import type { Session } from '@/context/machine';
import { isProgramShot } from '@/lib/program-progress';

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

// The groups that tare, dispense, settle or backflush, one bit each. The machine counts a shot when its valve
// closes, before the status says so. The scale phase lasts from the tare to the final weight without a gap.
export function groupsInUse(groups: Pick<Snapshot['groups'][number], 'cycle' | 'extracting'>[] = [],
  balance?: Pick<NonNullable<Session['balance']>, 'groups' | 'monitorLost'>) {
  const phases = balance && !balance.monitorLost ? balance.groups : [];
  let bits = 0;
  for (const [i, { extracting, cycle }] of groups.entries()) {
    if (extracting || cycle || (phases[i] && phases[i].phase !== 'idle')) bits |= 1 << i;
  }
  return bits;
}

// Settings change only while the machine is live and doing nothing.
export function isBusy({ snapshot, updating, reconnecting }: Session) {
  return (
    !snapshot || reconnecting || snapshot.pump || activitiesFor(snapshot).length > 0 || !!updating
  );
}

// Program by weight reserves the machine from Arm until its result is saved.
export function isProgramActive({ balance }: Session) {
  if (!balance || balance.monitorLost) return false;
  return balance.programState === 'armed' || isProgramShot(balance.programState);
}

const idleHint = 'Available when the machine is idle';

// Why the machine takes no changes now. Every page shows it the same way.
export function writeBlock({ online, updating = false, busy, programActive = false, writing = false, reading = false }: {
  busy: boolean; online: boolean; programActive?: boolean; reading?: boolean; updating?: boolean; writing?: boolean;
}) {
  if (!online) return 'Available when the machine is connected';
  if (updating) return 'Available when the firmware update is finished';
  if (programActive) return 'Available when Program by weight is finished or canceled';
  if (busy) return idleHint;
  if (writing) return 'Wait for the current change to finish.';
  return reading ? 'Reading machine values…' : undefined;
}

// Why Program by weight cannot arm now. Its page stays usable.
export function armBlock(session: Session) {
  const { balance, snapshot, updating } = session;
  const reason = writeBlock({ online: !!balance && !balance.monitorLost, updating: !!updating, busy: isBusy(session) });
  return reason === idleHint && snapshot && snapshot.programming !== 'Off'
    ? 'The keypad is being programmed. Finish or cancel that on the machine, then arm.' : reason;
}
