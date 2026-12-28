import type { LogLine } from '@/ble/machine-connection';

export function filterLogs(lines: LogLine[], source: string, query: string) {
  const search = query.trim().toLowerCase();
  return lines.filter((line) =>
    (!source || line.source === source) &&
    (!search || `${line.source} ${line.text}`.toLowerCase().includes(search)),
  );
}
