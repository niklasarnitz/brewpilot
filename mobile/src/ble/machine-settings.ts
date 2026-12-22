// Machine-command OK payloads only; the transport owns pairing, framing and request IDs.
import { op, type MachineRequest } from '../lib/machine-commands.ts';

export const groupCounters = [
  'Left single', 'Left double', 'Right single', 'Right double', 'Continuous',
  'Extractions', 'Interrupted extractions', 'Completed backflushes', 'Valve open (ms)', 'Flow pulses',
] as const;
export const machineCounters = [
  'Tea dispensations', 'Boiler fills', 'Boiler fill (ms)', 'Pump runtime (ms)', 'Cumulative uptime (ms)',
] as const;
export const diagnosticCodes = [
  'Unreadable settings', 'Settings save failed', 'Unreadable shot history', 'Shot history save failed',
  'Unreadable diagnostic journal', 'Diagnostic journal save failed', 'Unexpected reset',
  'Watchdog unavailable', 'Flow sensors unavailable', 'Boiler probe read failed',
  'Prolonged boiler fill', 'No flow detected', 'Scale unavailable', 'Weight operation stopped',
  'Scale session failed', 'Scale handoff timed out', 'Scale readings lost', 'Cup removed from scale',
] as const;
export const diagnosticSources = ['Storage', 'Boot', 'Boiler', 'Flow', 'Scale'] as const;
export const scaleDrivers = ['Acaia', 'Bookoo', 'Felicita'] as const;

function invalid(): never {
  throw new Error('Invalid machine data. Check the firmware version.');
}

class Reader {
  private offset = 0;
  private readonly view: DataView;
  private readonly bytes: Uint8Array;

  constructor(bytes: Uint8Array) {
    this.bytes = bytes;
    this.view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  }

  take(size: number) {
    const index = this.offset;
    this.offset += size;
    if (this.offset > this.view.byteLength) invalid();
    return index;
  }

  byte(max = 255) {
    const value = this.view.getUint8(this.take(1));
    return value > max ? invalid() : value;
  }

  flag() { return this.byte(1) === 1; }
  u16() { return this.view.getUint16(this.take(2), true); }
  u32() { return this.view.getUint32(this.take(4), true); }
  u64() { return this.view.getBigUint64(this.take(8), true); }
  i32() { return this.view.getInt32(this.take(4), true); }
  i16() { return this.view.getInt16(this.take(2), true); }

  text(limit = 48) {
    const count = this.byte(limit);
    const from = this.take(count);
    return new TextDecoder('utf-8', { fatal: true, ignoreBOM: true }).decode(this.bytes.subarray(from, from + count));
  }

  end<T>(value: T) {
    return this.offset === this.view.byteLength ? value : invalid();
  }
}

export type ScaleIdentity = { address: number[]; addressType: number; driver: number };
export type Cleaning = { pumpMs: number; pauseMs: number; cycles: number; reminderEvery: number };
const doseStates = ['loaded', 'unreadable', 'unavailable'] as const;
const cleaningStates = ['ready', 'unreadable', 'unavailable'] as const;

export type FoundScale = ScaleIdentity & { name: string };

function readIdentity(r: Reader): ScaleIdentity {
  const address = Array.from({ length: 6 }, () => r.byte());
  if (!address.some(Boolean)) return invalid();
  return { address, addressType: r.byte(3), driver: r.byte(2) };
}

const readAssignment = (r: Reader) => r.flag() ? readIdentity(r) : undefined;

export function decodeFoundScales(bytes: Uint8Array): FoundScale[] {
  const r = new Reader(bytes);
  const count = r.byte();
  return r.end(Array.from({ length: count }, () => ({ ...readIdentity(r), name: r.text(20) })));
}

export function sameScale(a?: ScaleIdentity, b?: ScaleIdentity) {
  return !!a && !!b && a.addressType === b.addressType && a.address.every((byte, i) => byte === b.address[i]);
}

export function decodeScaleAssignments(bytes: Uint8Array) {
  const r = new Reader(bytes);
  const primary = readAssignment(r);
  const secondary = readAssignment(r);
  if (secondary && !primary) return invalid();
  return r.end({ primary, secondary });
}

export function decodeSettings(bytes: Uint8Array) {
  const r = new Reader(bytes);
  const revision = r.u32();
  const mode = r.byte(2);
  const doseState = doseStates[r.byte(doseStates.length - 1)];
  const targets = Array.from({ length: 4 }, () => r.u32());
  const names = Array.from({ length: 4 }, () => r.text(32));
  const cleaningState = cleaningStates[r.byte(cleaningStates.length - 1)];
  const cleaning = { pumpMs: r.u32(), pauseMs: r.u32(), cycles: r.u32(), reminderEvery: r.u32() };
  if (!cleaning.pumpMs || cleaning.cycles < 1 || cleaning.cycles > 255) invalid();
  const teaMs = r.u32();
  const scale = readAssignment(r);
  return r.end({ revision, mode, doseState, targets, names, cleaningState, cleaning, teaMs, scale });
}

export function decodeHealth(bytes: Uint8Array) {
  const r = new Reader(bytes);
  const firmware = r.text(), board = r.text(), model = r.text();
  const uptimeSeconds = r.u32(), boot = r.u32(), freeHeap = r.u32(), minimumHeap = r.u32();
  const resetReason = r.u32(), loopUs = r.u32(), maxLoopUs = r.u32(), rssi = r.i16();
  const available = r.flag(), used = r.u32(), free = r.u32(), total = r.u32();
  const sampled = r.flag(), status = r.i32(), raw = r.i32();
  const flow = Array.from({ length: 2 }, () => ({ sampleMs: r.u64(), pulses: r.u32(), lastEdgeMs: r.u32() }));
  return r.end({
    firmware, board, model, uptimeSeconds, boot, freeHeap, minimumHeap, resetReason, loopUs, maxLoopUs, rssi,
    storage: available ? { used, free, total } : undefined,
    probe: sampled ? { status, raw } : undefined, flow,
  });
}

export function decodeCounters(bytes: Uint8Array) {
  const r = new Reader(bytes);
  const reliable = r.flag();
  const groups = Array.from({ length: 2 }, () => groupCounters.map(() => r.u64()));
  const machine = machineCounters.map(() => r.u64());
  const sinceCleaning = [r.u64(), r.u64()];
  const flags = r.byte(7);
  return r.end({ reliable, groups, machine, sinceCleaning, reminders: [!!(flags & 1), !!(flags & 2)], concurrent: !!(flags & 4) });
}

function stamp(r: Reader) {
  return { boot: r.u32(), uptimeSeconds: r.u32(), unixSeconds: r.u32() };
}

export function decodeEvent(bytes: Uint8Array, index: number) {
  const r = new Reader(bytes);
  const count = r.byte(20);
  const event = index < count ? {
    at: stamp(r), measurement: r.i32(), code: r.byte(), context: r.byte(),
    source: r.byte(), severity: r.byte(1), firmware: r.text(),
  } : undefined;
  return r.end({ count, event });
}

export function decodeDiagnosticTotal(bytes: Uint8Array) {
  const r = new Reader(bytes);
  return r.end({ count: r.u32(), active: r.u32(), first: stamp(r), last: stamp(r) });
}

export type MachineSettings = ReturnType<typeof decodeSettings>;
export const programStates = ['idle', 'open', 'armed', 'running', 'saving', 'saved', 'failed'] as const;
const calibrationStates = ['idle', 'armed', 'running', 'settling', 'saved', 'failed'] as const;
const phases = ['idle', 'taring', 'running', 'settling'] as const;
const teachingCommands = { cancel: 0, open: 1, arm: 2, disarm: 3 } as const;
export type TeachingCommand = keyof typeof teachingCommands;

export function decodeScaleActivity(bytes: Uint8Array) {
  const r = new Reader(bytes);
  if (r.byte() !== 1) invalid();
  const programState = programStates[r.byte(6)];
  const calibration = calibrationStates[r.byte(5)];
  const group = r.byte(2);
  if ((calibration === 'idle') !== (group === 0)) invalid();
  const perLitre = [r.u16(), r.u16()];
  const groups = [1, 2].map(() => {
    const link = r.byte(4), phase = phases[r.byte(3)], tenths = r.i32();
    return { link, phase, grams: link === 3 && tenths !== -0x80000000 ? tenths / 10 : null };
  });
  return r.end({ programState, calibration, group, perLitre, groups });
}

export function selectScaleObservation({ calibration, group, groups }: ReturnType<typeof decodeScaleActivity>) {
  const calibrating = calibration === 'armed' || calibration === 'running' || calibration === 'settling';
  let index = calibrating ? group - 1 : groups.findIndex(({ phase }) => phase === 'taring' || phase === 'running');
  if (index < 0) index = groups.findIndex(({ phase }) => phase === 'settling');
  if (index < 0) index = Math.max(0, groups.findIndex(({ link }) => link === 3));
  const observation = groups[index];
  return { ...observation, owner: observation.phase === 'idle' ? 0 : index + 1 };
}

export type MachineHealth = ReturnType<typeof decodeHealth>;
export type MachineCounters = ReturnType<typeof decodeCounters>;
export type DiagnosticEvent = NonNullable<ReturnType<typeof decodeEvent>['event']>;
export type DiagnosticTotal = ReturnType<typeof decodeDiagnosticTotal>;
export class MachineInputError extends Error {}

export type CounterReset =
  | { scope: 'groupCounter'; group: number; counter: number }
  | { scope: 'machineCounter'; counter: number }
  | { scope: 'group' | 'cleaning'; group: number }
  | { scope: 'usage' };

export function parseUnsigned(text: string, min = 0, max = 0xffffffff) {
  const value = text.trim();
  const number = Number(value);
  return /^\d+$/.test(value) && number >= min && number <= max ? number : undefined;
}

export function parseTarget(text: string, mode: number) {
  const value = text.trim();
  if (!value) return 0;
  if (mode !== 1) return parseUnsigned(value, 1);
  if (!/^\d{1,3}(?:[.,]\d)?$/.test(value)) return undefined;
  const tenths = Math.round(Number(value.replace(',', '.')) * 10);
  return tenths >= 10 && tenths <= 1000 ? tenths : undefined;
}

export function formatScaleAddress(address: readonly number[]) {
  return Array.from(address).reverse().map((byte) => byte.toString(16).padStart(2, '0').toUpperCase()).join(':');
}

export function validDoseName(name: string) {
  for (const character of name) {
    const code = character.codePointAt(0)!;
    if (code < 32 || code === 127) return false;
  }
  return new TextEncoder().encode(name).length <= 32;
}

function word(value: number) {
  if (!Number.isInteger(value) || value < 0 || value > 0xffffffff) throw new MachineInputError('Enter a valid whole number.');
  return [value & 255, (value >>> 8) & 255, (value >>> 16) & 255, value >>> 24];
}

function modeByte(mode: number) {
  if (![0, 1, 2].includes(mode)) throw new MachineInputError('Select a dose mode.');
  return mode;
}

function nameBytes(name: string) {
  if (!validDoseName(name)) throw new MachineInputError('Dose names allow up to 32 UTF-8 bytes and no control characters.');
  return new TextEncoder().encode(name.trim() ? name : '');
}

function targetBytes(targets: readonly number[]) {
  if (targets.length !== 4) throw new MachineInputError('Enter four dose targets.');
  return targets.flatMap(word);
}

function ordinal(value: number, min: number, max: number) {
  if (!Number.isInteger(value) || value < min || value > max) throw new MachineInputError('Invalid selection.');
  return value;
}

function identityBytes({ address, addressType, driver }: ScaleIdentity) {
  if (address.length !== 6 || !address.some(Boolean)) throw new MachineInputError('Select a scale.');
  return [...address.map((byte) => ordinal(byte, 0, 255)), ordinal(addressType, 0, 3), ordinal(driver, 0, 2)];
}

function resetBytes(reset: CounterReset) {
  switch (reset.scope) {
    case 'groupCounter': return [0, ordinal(reset.group, 1, 2), ordinal(reset.counter, 0, groupCounters.length - 1), 1];
    case 'machineCounter': return [1, 0, ordinal(reset.counter, 0, machineCounters.length - 1), 1];
    case 'group': return [2, ordinal(reset.group, 1, 2), 0, 1];
    case 'cleaning': return [3, ordinal(reset.group, 1, 2), 0, 1];
    case 'usage': return [4, 0, 0, 1];
  }
}

const cleaningFields = ['pumpMs', 'pauseMs', 'cycles', 'reminderEvery'] as const;

function cleaningWords(values: Partial<Cleaning>) {
  const { pumpMs, pauseMs, cycles, reminderEvery } = values;
  return [...word(pumpMs === undefined ? 0 : ordinal(pumpMs, 1, 0xffffffff)), ...word(pauseMs ?? 0),
    ...word(cycles === undefined ? 0 : ordinal(cycles, 1, 255)), ...word(reminderEvery ?? 0)];
}

export function machineCommands(request: MachineRequest) {
  const read = (op: number, bytes: number[] = []) => request(op, Uint8Array.from(bytes));
  const write = async (op: number, bytes: number[]) => {
    if ((await read(op, bytes)).length !== 0) invalid();
  };
  return {
    settings: async () => decodeSettings(await read(op.settings)),
    settingsForEdit: async () => decodeSettings(await request(op.settings, new Uint8Array(0), true)),
    health: async () => decodeHealth(await read(op.health)),
    counters: async () => decodeCounters(await read(op.counters)),
    event: async (index: number) => decodeEvent(await read(op.diagnostics, [0, ordinal(index, 0, 19)]), index),
    total: async (code: number) => decodeDiagnosticTotal(await read(op.diagnostics, [1, ordinal(code, 0, diagnosticCodes.length - 1)])),
    scaleAssignments: async () => decodeScaleAssignments(await read(op.scaleAssignments)),
    scaleActivity: async () => decodeScaleActivity(await read(op.scaleActivity)),
    teach: (command: TeachingCommand, tenths = 0) => {
      const target = command === 'arm' ? ordinal(tenths, 10, 1000) : 0;
      return write(op.teach, [teachingCommands[command], target & 255, target >>> 8]);
    },
    calibrate: (command: 'cancel' | 'arm' | 'disarm', group: number) =>
      write(op.calibrate, [{ cancel: 0, arm: 1, disarm: 2 }[command], ordinal(group, 1, 2)]),
    setMode: (revision: number, mode: number) => write(op.setMode, [...word(revision), modeByte(mode), 1]),
    setTargets: (revision: number, targets: readonly number[]) => write(op.setTargets, [...word(revision), ...targetBytes(targets)]),
    setName: (button: number, name: string) => write(op.setName, [ordinal(button, 0, 3), ...nameBytes(name)]),
    setCleaning: (values: Partial<Cleaning>) => {
      const mask = cleaningFields.reduce((bits, key, index) => bits | (values[key] === undefined ? 0 : 1 << index), 0);
      if (!mask) throw new MachineInputError('Change at least one cleaning setting.');
      return write(op.setCleaning, [mask, ...cleaningWords(values)]);
    },
    repairCleaning: (values: Cleaning) => {
      if (cleaningFields.some((key) => values[key] === undefined))
        throw new MachineInputError('Enter all four cleaning settings.');
      return write(op.repairCleaning, [1, ...cleaningWords(values)]);
    },
    setScale: (primary: ScaleIdentity, secondary?: ScaleIdentity | null) => {
      const bytes = identityBytes(primary);
      // Only an explicit null unassigns group 2. Omission preserves the firmware's current assignment.
      if (secondary === null) bytes.push(0);
      else if (secondary) bytes.push(1, ...identityBytes(secondary));
      return write(op.setScale, bytes);
    },
    removeScales: () => write(op.setScale, []),
    // Each request keeps the machine searching for five more seconds and lists the scales found so far.
    searchScales: async () => decodeFoundScales(await read(op.searchScales)),
    setSecondaryScale: (secondary: ScaleIdentity | null) =>
      write(op.setSecondaryScale, secondary ? [1, ...identityBytes(secondary)] : [0]),
    reset: (reset: CounterReset) => write(op.reset, resetBytes(reset)),
    clearDiagnostics: () => write(op.clearDiagnostics, [1]),
    repairDoses: (revision: number, mode: number, targets: readonly number[], names: readonly string[]) => {
      if (names.length !== 4) throw new MachineInputError('Enter four dose names.');
      const encoded = names.flatMap((name) => {
        const bytes = nameBytes(name);
        return [bytes.length, ...bytes];
      });
      return write(op.repairDoses, [...word(revision), modeByte(mode), 1, ...targetBytes(targets), ...encoded]);
    },
    setTea: (teaMs: number) => write(op.setTea, word(ordinal(teaMs, 1, 0xffffffff))),
  };
}

export type MachineCommands = ReturnType<typeof machineCommands>;

export async function readEvents(commands: Pick<MachineCommands, 'event'>) {
  const events: DiagnosticEvent[] = [];
  for (let index = 0; index < 20; index++) {
    const { count, event } = await commands.event(index);
    if (event) events.push(event);
    if (index + 1 >= count) break;
  }
  return events;
}

export async function readDiagnosticTotals(commands: Pick<MachineCommands, 'total'>) {
  const totals = [];
  for (let code = 0; code < diagnosticCodes.length; code++) {
    totals.push(await commands.total(code).catch(() => undefined));
  }
  return totals;
}
