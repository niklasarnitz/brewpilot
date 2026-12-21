import type { LogLine } from '@/hooks/use-machine';

export const logSeverities = ['All', 'Notice', 'Warning', 'Error', 'Unclassified'] as const;

export function logSeverity({ source, text }: LogLine) {
  // UART lines carry a subsystem and free text, not severity. Classify only known messages.
  if (source === 'NOTICE') return 1;
  if (source === 'SCALE' && /^Group [12]: weight dose stopped, scale lost$/.test(text)) return 2;
  if (source === 'BOILER' && text.startsWith('Probe ADC error ')) return 3;
  if (source === 'NVS' && /^(?:Unreadable (?:record|setting): |Write not confirmed: |Could not open NVS$)/.test(text)) return 3;
  if (source === 'BREW' && text === 'Dose settings unreadable; automatic dosing disabled') return 3;
  return 4;
}

export function filterLogs(lines: LogLine[], source: string, severity: number, query: string) {
  const search = query.trim().toLowerCase();
  return lines.filter((line) =>
    (!source || line.source === source) &&
    (!severity || logSeverity(line) === severity) &&
    (!search || `${line.source} ${line.text}`.toLowerCase().includes(search)),
  );
}
