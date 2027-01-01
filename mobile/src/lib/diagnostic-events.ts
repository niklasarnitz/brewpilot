import { diagnosticCodes, type DiagnosticEvent, type DiagnosticTotal, type MachineHealth } from '@/ble/machine-settings';
import { formatCount, formatDate, formatDuration } from '@/lib/format';

const settings = [
  'Doses', 'Scale', 'Hot water', 'Cleaning', 'Group 1 calibration', 'Group 2 calibration',
  'Network', 'History boot', 'Usage counters', 'Shot identity', 'Shot history namespace', 'LAN identity', 'Machine name',
];

// The machine keeps no total for these, so they stay out of diagnosticCodes.
const codesWithoutTotal: Record<number, string> = { 18: 'Wi-Fi update failed' };

function settingName(index: number, twoGroups: boolean) {
  return index === 4 && !twoGroups ? 'Calibration' : settings[index];
}

// The settings, groups or slots a fault affects now, one bit each. A failed save of the cleaning settings
// stays set until other values are saved, so it may be long over.
export function activeContexts(code: number, active: number) {
  return code === 1 ? active & ~(1 << 3) : active;
}

// A fault that lasts, with the settings it affects. active has a bit for each.
export function faultTitle(code: number, active: number, twoGroups: boolean) {
  const names = code > 1 ? [] : settings.map((_, i) => settingName(i, twoGroups)).filter((_, i) => (active & (1 << i)) !== 0);
  return names.length ? `${diagnosticCodes[code]}: ${names.join(', ')}` : diagnosticCodes[code];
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

const unbroken = (text: string) => text.replaceAll(' ', '\u00a0');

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
  return `${count} · ${unbroken(`${formatDuration(age / 1000, 1)} ago`)}`;
}

// The faults since the last clear: active ones first, then the latest first. The place in totals is the code.
// A fault that outlasts a clear is active without a count.
export function occurredFaults(totals: readonly DiagnosticTotal[]) {
  return totals.map((total, code) => ({ ...total, code, active: activeContexts(code, total.active) }))
    .filter(({ count, active }) => count || active)
    .sort((a, b) => Number(!!b.active) - Number(!!a.active)
      || b.last.boot - a.last.boot || b.last.uptimeSeconds - a.last.uptimeSeconds);
}

// "Active now · First: 22 Dec 09:12 · Last: Today 11:12", or only the time of a single one.
export function occurrenceLabel({ active, count, first, last }: DiagnosticTotal) {
  // A date stays on one line. The time since a start is too long for that.
  const time = (at: DiagnosticTotal['first']) => at.unixSeconds ? unbroken(stampLabel(at)) : stampLabel(at);
  const times = count > 1 ? [`First: ${time(first)}`, `Last: ${time(last)}`] : count ? [time(last)] : [];
  return [...(active ? ['Active now'] : []), ...times].join(' · ');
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
