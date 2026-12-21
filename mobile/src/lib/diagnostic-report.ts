import type { Board } from '@/ble/firmware';
import type { decodeBackflush, decodeDoses, decodeNetwork, decodeScale, Snapshot } from '@/ble/protocol';
import type { LogLine } from '@/hooks/use-machine';

type DiagnosticInput = {
  board?: Board;
  snapshot?: Snapshot;
  wash?: Pick<ReturnType<typeof decodeBackflush>, 'count'>;
  dosing?: Pick<ReturnType<typeof decodeDoses>, 'pulses' | 'perLitre'>;
  balance?: Pick<ReturnType<typeof decodeScale>, 'mode' | 'targets' | 'link'> & { monitorLost?: boolean };
  mqtt?: { link: ReturnType<typeof decodeNetwork>['link'] | null };
  lines?: readonly LogLine[];
};

// Match whole messages emitted by current firmware (appLog calls in src/). A subsystem
// label alone cannot make the message safe: even current MQTT logs can contain a free-form key.
const safeLogs = new Map<string, readonly RegExp[]>([
  ['BOILER', [
    /^(?:Start filling|Stop filling|Overfill a little)$/,
    /^Boiler is (?:not )?full; raw value: -?\d{1,10}$/,
    /^Probe ADC error -?\d{1,10}; fill disabled until next valid sample$/,
  ]],
  ['WIFI', [/^(?:Disabled|Connecting|Connected|Disconnected|Paused for the firmware update)$/]],
  ['MQTT', [/^Broker (?:connected|disconnected)$/]],
  ['BLE', [/^(?:Advertising failed|BLE unavailable; continuing with USB only)$/]],
  ['NVS', [/^(?:Could not open NVS|Dose migration marker not confirmed|Unsupported dose record version)$/]],
  ['BREW', [
    /^(?:Dose saved|Dose save not confirmed|Dose settings unreadable; automatic dosing disabled)$/,
    /^Group [12]: finished at \d{1,10} pulses; target: \d{1,10}; difference: \d{1,10}$/,
  ]],
  ['SCALE', [/^Group [12]: weight dose (?:canceled|stopped, scale lost|unavailable: scale not ready, in use or saving a result)$/]],
  ['BACKFLUSH', [
    /^Group [12]: (?:starting auto backflush sequence|auto backflush canceled|complete after \d{1,3} cycles)$/,
  ]],
  ['NOTICE', [/^Group [12]: dose [1-4] is unset$/]],
]);

function reportLogs(lines: readonly LogLine[]) {
  const entries = [];
  for (const { time, source, text } of lines) {
    if (!safeLogs.get(source)?.some((pattern) => pattern.test(text))) continue;
    // The app records local HH:MM:SS; never copy arbitrary timestamp strings.
    if (!/^\d{2}:\d{2}:\d{2}$/.test(time)) continue;
    entries.push({ time, source, text });
  }
  return { entries, omitted: lines.length - entries.length };
}

// A support snapshot, not a configuration backup. Do not spread session or decoded objects:
// protocol additions and app state can carry credentials, identifiers, or user-entered text.
export function diagnosticReport({ board, snapshot, wash, dosing, balance, mqtt, lines }: DiagnosticInput) {
  return JSON.stringify({
    build: board && {
      machine: board.machine,
      pcb: board.pcb,
      firmware: board.firmware,
      protocol: board.protocol,
    },
    settings: {
      backflushCycles: wash?.count,
      dosePulses: dosing && Array.from(dosing.pulses),
      pulsesPerLitre: dosing && Array.from(dosing.perLitre),
      doseMode: balance?.mode,
      weightTargetsDecigrams: balance?.mode === 1 ? Array.from(balance.targets) : undefined,
    },
    health: {
      model: snapshot?.model,
      uptimeSeconds: snapshot?.uptime,
      boilerFilling: snapshot?.filling,
      boilerFillWarning: snapshot?.boilerFillWarning,
      pumpActive: snapshot?.pump,
      groups: snapshot?.groups.map(({ enabled, extracting, noFlow, pulses }) => ({ enabled, extracting, noFlow, pulses })),
      networkLink: mqtt?.link,
      scaleLink: balance?.link,
      scaleMonitorLost: balance?.monitorLost,
    },
    logs: lines && reportLogs(lines),
  }, null, 2);
}
