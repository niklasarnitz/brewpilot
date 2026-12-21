import type { Board } from '@/ble/firmware';
import type { DiagnosticEvent, DiagnosticTotal, MachineCounters, MachineHealth, MachineSettings } from '@/ble/machine-settings';
import type { decodeBackflush, decodeDoses, decodeNetwork, decodeScale, Snapshot } from '@/ble/protocol';
import type { LogLine } from '@/hooks/use-machine';

type DiagnosticInput = {
  board?: Board;
  snapshot?: Snapshot;
  wash?: Pick<ReturnType<typeof decodeBackflush>, 'count'>;
  dosing?: Pick<ReturnType<typeof decodeDoses>, 'pulses' | 'perLitre'>;
  balance?: Pick<ReturnType<typeof decodeScale>, 'mode' | 'targets' | 'link'> & { monitorLost?: boolean };
  mqtt?: { link: ReturnType<typeof decodeNetwork>['link'] | 'applying' | null };
  lines?: readonly LogLine[];
  settings?: MachineSettings;
  health?: MachineHealth;
  counters?: MachineCounters;
  events?: readonly DiagnosticEvent[];
  totals?: readonly (DiagnosticTotal | undefined)[];
  legacy?: boolean;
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
  ['BLE', [/^(?:Advertising failed|(?:BLE|Factory MAC) unavailable; continuing with USB only)$/]],
  ['BOOT', [/^Loop watchdog unavailable \(-?\d{1,10}\); machine disabled$/, /^Flow interrupts unavailable; machine disabled$/]],
  ['OTA', [/^Reading the image state FAILED \(0x[\da-f]{1,8}\)$/, /^Confirming new image (?:succeeded|FAILED) \(0x[\da-f]{1,8}\)$/]],
  ['NVS', [
    /^(?:Could not open NVS|Dose migration marker not confirmed|Unsupported dose record version)$/,
    /^Dose record missing after migration or marker unreadable$/,
    /^Unreadable record: (?:config|DIAG|USAGE|DOSE_CFG|DOSES|SCALE(?:_ID)?|CLEANING|SHOT[01]\d)$/,
    /^Unreadable setting: (?:DOSE_CFG_SEEN|DOSES_SEEN|SHOT_EPOCH(?:_SEEN)?|FM_P_[LR]_[SD])$/,
    /^(?:Unreadable setting|Write not confirmed): (?:T_M|BF_CYCLES|FM_PPL_[12]|BOOTS)$/,
  ]],
  ['SHOT', [
    /^Invalid or unreadable record in slot \d{1,2}$/,
    /^Group [12]: shot \d{1,10} recorded, \d{1,5}\.\d s, \d{1,5} pulses$/,
    /^Shot \d{1,10} (?:saved|NOT saved)$/,
  ]],
  ['TEA', [/^(?:Start extracting|Stop extracting|Entered programming; press Tea to start learning|Tea duration (?:NOT )?saved; left programming)$/]],
  ['HW', [
    /^Group [12]: (?:auto backflush combo detected|continuous(?: held)?|(?:left|right) (?:single|double))$/,
    /^Relay: (?:Enable|Disable) Pump$/,
    /^Solenoid: (?:Open|Close) (?:Boiler Fill|Group One|Group Two|Tea Water Cold Water)$/,
  ]],
  ['BREW', [
    /^(?:Dose saved|Dose save not confirmed|Dose settings unreadable; automatic dosing disabled)$/,
    /^Group [12]: finished at \d{1,10} pulses; target: \d{1,10}; difference: \d{1,10}$/,
    /^Group [12]: finished at \d{1,20} ms; target: \d{1,10}; difference: \d{1,20}$/,
    /^Group [12]: canceled extraction at \d{1,20} of \d{1,10} (?:ms|pulses)$/,
    /^Group [12]: stopped continuous extraction at \d{1,10} pulses$/,
    /^Group [12]: start extraction targeting \d{1,10} (?:ms|pulses)$/,
    /^Group [12]: (?:start continuous extraction|programming selection canceled|entered programming mode|learning dose)$/,
  ]],
  ['SCALE', [/^Group [12]: weight dose (?:canceled|stopped, scale lost|unavailable: scale not ready, in use or saving a result)$/]],
  ['BACKFLUSH', [
    /^Group [12]: (?:starting auto backflush sequence|auto backflush canceled|complete after \d{1,3} cycles)$/,
    /^Group [12]: pause complete, starting extract phase \d{1,3}$/,
    /^Group [12]: extract phase \d{1,3} complete, starting pause$/,
  ]],
  ['NOTICE', [/^Group [12]: dose [1-4] is unset$/]],
]);

function reportLogs(lines: readonly LogLine[]) {
  const entries = [];
  for (const { time, source, text } of lines) {
    if (/[\r\n\u2028\u2029]/.test(text) || time.length !== 8) continue;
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

function reportStamp({ boot, uptimeSeconds, unixSeconds }: DiagnosticTotal['first']) {
  return { boot, uptimeSeconds, unixSeconds: unixSeconds || undefined };
}

function reportTotals(totals: NonNullable<DiagnosticInput['totals']>) {
  return totals.map((total) => total ? {
    count: total.count,
    activeContexts: total.active,
    first: total.count ? reportStamp(total.first) : undefined,
    last: total.count ? reportStamp(total.last) : undefined,
  } : null);
}

function reportAvailability({ settings, health, counters, events, totals, lines, legacy }: DiagnosticInput) {
  const missing = legacy ? 'unsupported' : 'unavailable';
  let totalStatus: string = missing;
  if (totals?.some(Boolean)) totalStatus = totals.every(Boolean) ? 'available' : 'partial';
  return {
    settings: settings ? 'available' : missing,
    controller: health ? 'available' : missing,
    counters: counters ? 'available' : missing,
    events: events ? 'available' : missing,
    totals: totalStatus,
    logs: lines ? 'available' : 'unavailable',
  };
}

// A support snapshot, not a configuration backup. Do not spread session or decoded objects:
// protocol additions and app state can carry credentials, identifiers, or user-entered text.
export function diagnosticReport(input: DiagnosticInput) {
  const { board, snapshot, wash, dosing, balance, mqtt, lines, settings, health, counters, events, totals } = input;
  return JSON.stringify({
    availability: reportAvailability(input),
    build: board && {
      machine: board.machine,
      pcb: board.pcb,
      firmware: firmwareLabel(board.firmware),
      protocol: board.protocol,
    },
    settings: settings ? {
      doseMode: settings.mode,
      doseState: settings.doseState,
      targets: settings.doseState === 'loaded' ? Array.from(settings.targets) : undefined,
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
      ...reportStamp(at), measurement, code, context, source, severity, firmware: firmwareLabel(firmware),
    })),
    totalsByCode: totals && reportTotals(totals),
    logs: lines && reportLogs(lines),
  }, null, 2);
}
