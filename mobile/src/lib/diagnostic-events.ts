import { diagnosticCodes, type DiagnosticEvent, type MachineHealth } from '@/ble/machine-settings';
import { formatCount, formatDate, formatDuration } from '@/lib/format';

const settings = [
  'Doses', 'Scale', 'Hot water', 'Cleaning', 'Group 1 calibration', 'Group 2 calibration',
  'Network', 'History boot', 'Usage counters', 'Shot identity', 'Shot history namespace', 'LAN identity',
];

// The machine keeps no total for these, so they stay out of diagnosticCodes.
const codesWithoutTotal: Record<number, string> = { 18: 'Wi-Fi update failed' };

function settingName(index: number, twoGroups: boolean) {
  return index === 4 && !twoGroups ? 'Calibration' : settings[index];
}

export function settingsFaults(active: number, twoGroups: boolean, events?: readonly DiagnosticEvent[]) {
  const names = settings.map((_, i) => settingName(i, twoGroups));
  const current = names.filter((_, i) => (active & (1 << i)) !== 0);
  const recorded = [2, 4, 5].filter((i) => !(active & (1 << i)) &&
    events?.some((event) => event.code === 0 && event.context === i)).map((i) => names[i]);
  return { current, recorded };
}

export function eventTitle(event: DiagnosticEvent, twoGroups: boolean) {
  const title = diagnosticCodes[event.code] ?? codesWithoutTotal[event.code] ?? `Machine event ${event.code}`;
  if (event.code === 0 || event.code === 1) {
    const setting = settingName(event.context, twoGroups);
    return setting ? `${title}: ${setting}` : title;
  }
  return twoGroups && (event.source === 3 || event.source === 4) && (event.context === 1 || event.context === 2)
    ? `Group ${event.context}: ${title}` : title;
}

export function stampLabel({ boot, uptimeSeconds, unixSeconds }: DiagnosticEvent['at']) {
  if (unixSeconds) return formatDate(unixSeconds * 1000);
  const label = boot ? `Boot ${boot}` : 'Unknown boot';
  return `${label}, ${formatDuration(uptimeSeconds)} after the start`;
}

// The machine keeps the time of the last pulse in 32 bits, so the age wraps after 49 days.
export function flowLabel({ pulses, sampleMs, lastEdgeMs }: MachineHealth['flow'][number]) {
  const count = `${formatCount(pulses)} pulses`;
  if (!pulses) return count;
  const age = Number(BigInt.asUintN(32, sampleMs - BigInt(lastEdgeMs)));
  return `${count} · last ${formatDuration(age / 1000)} ago`;
}

export function eventKey({ at, code, context, measurement, source, severity, firmware }: DiagnosticEvent) {
  return JSON.stringify([at.boot, at.uptimeSeconds, at.unixSeconds, code, context, measurement, source, severity, firmware]);
}

// The ring has no occurrence IDs. Match its retained overlap in order so a repeated
// condition can still make a second appearance without replaying the old window.
export function newEvents(previous: readonly DiagnosticEvent[], current: readonly DiagnosticEvent[]) {
  const before = previous.map(eventKey);
  const after = current.map(eventKey);
  for (let overlap = Math.min(before.length, after.length); overlap > 0; overlap--) {
    if (before.slice(-overlap).every((key, index) => key === after[index])) return current.slice(overlap);
  }
  return current.slice();
}
