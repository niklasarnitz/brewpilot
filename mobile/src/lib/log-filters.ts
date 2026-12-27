import type { LogLine } from '@/ble/machine-connection';

export const logSeverities = ['All', 'Notice', 'Warning', 'Error', 'Unclassified'] as const;

const errorLogs = new Map([
  ['BOILER', /^Probe ADC error /],
  ['NVS', /^(?:Could not (?:read|remove unreadable) record: |Write not confirmed: |Could not open NVS$)/],
  ['BREW', /^(?:Dose settings unavailable; automatic dosing disabled|Dose save not confirmed)$/],
  ['TEA', /^Tea duration NOT saved; left programming$/],
  ['SHOT', /^Shot \d{1,10} NOT saved$/],
  ['BOOT', /^(?:Loop watchdog unavailable \(-?\d{1,10}\)|Flow interrupts unavailable); machine disabled$/],
  ['OTA', /^(?:Reading the image state|Confirming new image) FAILED \(0x[\da-f]{1,8}\)$/],
]);

export function logSeverity({ source, text }: LogLine) {
  // UART lines carry a subsystem and free text, not severity. Classify only known messages.
  if (source === 'NOTICE') return 1;
  if (source === 'SCALE' && /^Group [12]: weight dose stopped, scale lost$/.test(text)) return 2;
  return errorLogs.get(source)?.test(text) ? 3 : 4;
}

export function filterLogs(lines: LogLine[], source: string, severity: number, query: string) {
  const search = query.trim().toLowerCase();
  return lines.filter((line) =>
    (!source || line.source === source) &&
    (!severity || logSeverity(line) === severity) &&
    (!search || `${line.source} ${line.text}`.toLowerCase().includes(search)),
  );
}
