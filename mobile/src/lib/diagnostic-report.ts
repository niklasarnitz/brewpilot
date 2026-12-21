import type { Board } from '@/ble/firmware';
import type { DiagnosticEvent, MachineCounters, MachineHealth, MachineSettings } from '@/ble/machine-settings';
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
  settings?: MachineSettings;
  health?: MachineHealth;
  counters?: MachineCounters;
  events?: readonly DiagnosticEvent[];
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

function firmwareLabel(value: string) {
  return /^(?:v\d+\.\d+\.\d+(?:-\d+-g[\da-f]{7,40})?|[\da-f]{7,40})(?:-dirty)?$/.test(value) ? value : undefined;
}

function reportHealth(health: MachineHealth) {
  return {
    firmware: firmwareLabel(health.firmware),
    board: /^\d+(?:\.\d+)+$/.test(health.board) ? health.board : undefined,
    model: health.model === 'rancilio-s27' || health.model === 'la-cimbali-m29-select' ? health.model : undefined,
    uptimeSeconds: health.uptimeSeconds,
    boot: health.boot,
    freeHeap: health.freeHeap,
    minimumHeap: health.minimumHeap,
    resetReason: health.resetReason,
    loopUs: health.loopUs,
    maxLoopUs: health.maxLoopUs,
    rssi: health.rssi,
    storage: health.storage && { used: health.storage.used, free: health.storage.free, total: health.storage.total },
    probe: health.probe && { status: health.probe.status, raw: health.probe.raw },
    flow: health.flow.map(({ sampleMs, pulses, lastEdgeMs }) => ({ sampleMs: String(sampleMs), pulses, lastEdgeMs })),
  };
}

// A support snapshot, not a configuration backup. Do not spread session or decoded objects:
// protocol additions and app state can carry credentials, identifiers, or user-entered text.
export function diagnosticReport({ board, snapshot, wash, dosing, balance, mqtt, lines, settings, health, counters, events }: DiagnosticInput) {
  return JSON.stringify({
    build: board && {
      machine: board.machine,
      pcb: board.pcb,
      firmware: firmwareLabel(board.firmware),
      protocol: board.protocol,
    },
    settings: settings ? {
      doseMode: settings.mode,
      doseFault: settings.doseFault,
      targets: settings.doseFault ? undefined : Array.from(settings.targets),
      pulsesPerLitre: dosing && Array.from(dosing.perLitre),
      backflushCycles: settings.cleaning.cycles,
      pumpMs: settings.cleaning.pumpMs,
      pauseMs: settings.cleaning.pauseMs,
      reminderEvery: settings.cleaning.reminderEvery,
      teaMs: settings.teaMs,
      scaleDriver: settings.scale?.driver,
    } : {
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
    controller: health && reportHealth(health),
    counters: counters && {
      reliable: counters.reliable,
      groups: counters.groups.map((group) => group.map(String)),
      machine: counters.machine.map(String),
      sinceCleaning: counters.sinceCleaning.map(String),
      reminders: Array.from(counters.reminders),
      concurrent: counters.concurrent,
    },
    events: events?.map(({ at, measurement, code, context, source, severity, firmware }) => ({
      boot: at.boot, uptimeSeconds: at.uptimeSeconds, unixSeconds: at.unixSeconds || undefined,
      measurement, code, context, source, severity, firmware: firmwareLabel(firmware),
    })),
    logs: lines && reportLogs(lines),
  }, null, 2);
}
