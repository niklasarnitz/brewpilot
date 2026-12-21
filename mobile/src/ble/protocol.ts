export const service = '6e400001-b5a3-f393-e0a9-e50e24dcca9e';
export const logs = '6e400003-b5a3-f393-e0a9-e50e24dcca9e';
export const telemetry = '6e400004-b5a3-f393-e0a9-e50e24dcca9e';
export const infoId = '6e400005-b5a3-f393-e0a9-e50e24dcca9e';
export const backflush = '6e400006-b5a3-f393-e0a9-e50e24dcca9e';
export const scale = '6e400007-b5a3-f393-e0a9-e50e24dcca9e';
export const network = '6e40000a-b5a3-f393-e0a9-e50e24dcca9e';
export const networkConfig = '6e40000b-b5a3-f393-e0a9-e50e24dcca9e';
export const doses = '6e40000c-b5a3-f393-e0a9-e50e24dcca9e';
export const history = '6e40000d-b5a3-f393-e0a9-e50e24dcca9e';
export const scaleActivity = '6e40000e-b5a3-f393-e0a9-e50e24dcca9e';
export const machineCommands = '6e40000f-b5a3-f393-e0a9-e50e24dcca9e';
export const networkTlsIssue = '6e400011-b5a3-f393-e0a9-e50e24dcca9e';
const telemetryV2 = '6e400012-b5a3-f393-e0a9-e50e24dcca9e';
export function networkStatus(link: number | 'applying' | null, config?: ReturnType<typeof decodeNetworkConfig>) {
  if (link === 'applying') return 'Applying settings…';
  if (link === 3) {
    if (!config) return 'Connected';
    return config.port === 0 ? 'Wi-Fi connected' : 'MQTT connected';
  }
  return link === null ? 'Status unavailable' : ['Off', 'Connecting to Wi-Fi…', 'Connecting to MQTT…'][link];
}

// Protocol 2 signs updates; 3 requires pairing before telemetry and adds machine commands.
export const oldestProtocol = 1;
export const newestProtocol = 3;

// What a machine's protocol means for this app: 'current' is the newest the app speaks,
// 'machine-older' can still be used but should be updated, 'app-older' needs a newer app.
export function compatibility(protocol: number) {
  if (protocol > newestProtocol) return 'app-older' as const;
  return protocol < newestProtocol ? ('machine-older' as const) : ('current' as const);
}

// Use the services exposed by this installation, including older builds without an info record.
export function capabilities(characteristics: {
  uuid: string; isReadable: boolean; isWritableWithResponse: boolean;
  isWritableWithoutResponse: boolean; isNotifiable: boolean;
}[], protocol?: number) {
  const find = (id: string) => characteristics.find((item) => item.uuid.toLowerCase() === id);
  const supported = protocol !== undefined && protocol >= oldestProtocol && protocol <= newestProtocol;
  const compatible = supported || !find(infoId);
  const writable = (id: string) => compatible && !!find(id)?.isReadable && !!find(id)?.isWritableWithResponse;
  const status = find(telemetryV2);
  const control = '6e400008-b5a3-f393-e0a9-e50e24dcca9e';
  const data = '6e400009-b5a3-f393-e0a9-e50e24dcca9e';
  return {
    statusFeed: status?.isReadable && status.isNotifiable ? telemetryV2 : telemetry,
    logs: !!find(logs)?.isNotifiable,
    scale: writable(scale) && !!find(scale)?.isNotifiable,
    scaleFeed: find(scaleActivity)?.isReadable && find(scaleActivity)?.isNotifiable ? scaleActivity : scale,
    // The program-by-weight session came with protocol 2.
    program: supported && protocol >= 2 && writable(scale) && !!find(scale)?.isNotifiable,
    network: writable(network),
    networkConfig: writable(network) && !!find(networkConfig)?.isReadable,
    networkTlsIssue: writable(network) && !!find(networkTlsIssue)?.isReadable,
    backflush: writable(backflush),
    doses: writable(doses) && !!find(doses)?.isNotifiable,
    history: writable(history) && !!find(history)?.isNotifiable,
    ota: supported && writable(control) && !!find(data)?.isWritableWithoutResponse,
  };
}

export function decodeNetwork(bytes: Uint8Array) {
  const [version, id, result, link] = bytes;
  if (bytes.length !== 4 || version !== 1 || result > 3 || link > 3)
    throw new Error('Invalid network status');
  return { id, result, link };
}

const tlsIssues = [
  undefined,
  'TLS needs a synchronized clock. Check that this Wi-Fi network allows internet time sync.',
  'The broker certificate is expired or not yet valid.',
  'The broker certificate could not be verified. Check its hostname and public certificate chain.',
  'The machine could not load its TLS trust bundle.',
];

export function decodeNetworkTlsIssue(bytes: Uint8Array) {
  return bytes.length === 1 ? tlsIssues[bytes[0]] : undefined;
}

export type NetworkMode = 'legacy' | 'wifi' | 'plain' | 'tls';

export function defaultMqttPort(mode: NetworkMode) {
  return mode === 'tls' ? '8883' : '1883';
}

// Keep custom ports explicit. A blank draft follows the selected transport's default.
export function mqttPortDraft(port: string, mode: NetworkMode) {
  return port === defaultMqttPort(mode) ? '' : port;
}

// A null password keeps the one saved on the machine (firmware with networkConfig only).
export type NetworkSettings = {
  mode?: NetworkMode;
  ssid: string;
  wifiPassword: string | null;
  host: string;
  port: string;
  username: string;
  mqttPassword: string | null;
};

// Everything saved except the passwords, which only report whether they are set.
export function decodeNetworkConfig(bytes: Uint8Array) {
  const [version, flags] = bytes;
  const tls = version === 0x82;
  if (bytes.length < 7 || (version !== 1 && !tls) || flags > 3)
    throw new Error('Invalid network settings');
  const decoder = new TextDecoder();
  const fields: string[] = [];
  let offset = 4;
  for (let i = 0; i < 3; i++) {
    const end = bytes.indexOf(0, offset);
    if (end < 0) throw new Error('Invalid network settings');
    fields.push(decoder.decode(bytes.subarray(offset, end)));
    offset = end + 1;
  }
  if (offset !== bytes.length) throw new Error('Invalid network settings');
  const port = bytes[2] | (bytes[3] << 8);
  const [ssid, host, username] = fields;
  if (port ? !ssid || !host : tls || host || username || (flags & 2))
    throw new Error('Invalid network settings');
  return { port, ssid, host, username, tls, wifiPassword: !!(flags & 1), mqttPassword: !!(flags & 2) };
}

export function matchingNetworkPasswords(
  draft: Pick<NetworkSettings, 'mode' | 'ssid' | 'host' | 'port' | 'username'>,
  saved?: ReturnType<typeof decodeNetworkConfig>,
) {
  return {
    wifiPassword: !!saved?.wifiPassword && saved.ssid === draft.ssid,
    mqttPassword: !!saved?.mqttPassword && draft.mode !== 'wifi' && (!saved.tls || draft.mode === 'tls') &&
      saved.host === draft.host && /^\d+$/.test(draft.port) && saved.port === +draft.port && saved.username === draft.username,
  };
}

function validBrokerHost(host: string) {
  const labels = host.split('.');
  return /^[0-9.]+$/.test(host)
    ? labels.length === 4 && labels.every((part) => /^(0|[1-9]\d{0,2})$/.test(part) && +part <= 255)
    : labels.every((part) => /^[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?$/i.test(part));
}

// The form's text and which saved passwords it still holds. A held password that was not
// retyped becomes null, which networkPayload sends as the keep marker (a lone 0xFF byte).
export function networkSettings(
  draft: Omit<NetworkSettings, 'wifiPassword' | 'mqttPassword'> & {
    wifiPassword: string;
    mqttPassword: string;
  },
  kept: { wifiPassword: boolean; mqttPassword: boolean },
): NetworkSettings {
  const secret = (key: 'wifiPassword' | 'mqttPassword') =>
    kept[key] && !draft[key] ? null : draft[key];
  return {
    ...draft,
    wifiPassword: secret('wifiPassword'),
    // Without a username the broker gets no credentials, so drop a kept password.
    mqttPassword: draft.username ? secret('mqttPassword') : draft.mqttPassword,
  };
}

export function networkPayload(settings: NetworkSettings | null) {
  if (!settings) return Uint8Array.of(0);
  const { mode, ssid, wifiPassword } = settings;
  const { host, port, username, mqttPassword } = mode === 'wifi'
    ? { host: '', port: '0', username: '', mqttPassword: '' }
    : settings;
  if (!ssid) throw new Error('Enter the Wi-Fi network name.');
  if (mode !== 'wifi' && !validBrokerHost(host))
    throw new Error('Enter a broker hostname or IPv4 address without a scheme or port.');
  if (mode !== 'wifi' && (!/^\d+$/.test(port) || +port < 1 || +port > 65535))
    throw new Error('Enter a port from 1 to 65535.');
  if (mqttPassword && !username) throw new Error('Enter a username for the MQTT password.');

  const encoder = new TextEncoder();
  if (wifiPassword && encoder.encode(wifiPassword).length < 8)
    throw new Error('Use at least 8 bytes for the Wi-Fi password or leave it empty.');
  let type = 1;
  if (mode === 'tls') type = 0x82;
  else if (mode === 'plain') type = 2;
  const bytes = [type, +port & 255, +port >> 8];
  for (const [name, value, limit] of [
    ['Network name', ssid, 32],
    ['Wi-Fi password', wifiPassword, 63],
    ['Broker host', host, 128],
    ['MQTT username', username, 64],
    ['MQTT password', mqttPassword, 128],
  ] as const) {
    if (value === null) {
      bytes.push(0xff, 0);
      continue;
    }
    const field = encoder.encode(value);
    if (field.includes(0)) throw new Error(`${name} cannot contain a null character.`);
    if (field.length > limit) throw new Error(`${name} must be at most ${limit} UTF-8 bytes.`);
    bytes.push(...field, 0);
  }
  return Uint8Array.from(bytes);
}

export async function saveNetwork(
  payload: Uint8Array,
  read: () => Promise<ReturnType<typeof decodeNetwork>>,
  write: (packet: Uint8Array) => Promise<void>,
) {
  const id = ((await read()).id % 255) + 1;
  for (let offset = 0; offset < payload.length; offset += 17) {
    const final = offset + 17 >= payload.length;
    const index = (offset / 17) | (final ? 0x80 : 0);
    await write(Uint8Array.of(1, id, index, ...payload.subarray(offset, offset + 17)));
  }
  return waitForCommit(read, id, () => true);
}

export const scaleModes = ['Volumetric', 'Brew by weight'];
export const doseModeLabels = [...scaleModes, 'Timed'];
// Byte 5: the one-time program-by-weight session.
export const programStates = ['idle', 'open', 'armed', 'running', 'saving', 'saved', 'failed'] as const;
export const scaleLinks = ['Off', 'Searching…', 'Connecting…', 'Connected', 'Signal lost'];
const phases = ['idle', 'taring', 'running', 'settling'] as const;

export function decodeScale(bytes: Uint8Array) {
  const [version, id, result, mode, link, program] = bytes;
  const extended = bytes.length === 20;
  const owner = extended ? bytes[18] : undefined;
  const phase = extended ? phases[bytes[19]] : undefined;
  if (
    (bytes.length !== 18 && !extended) ||
    (extended && (bytes[18] > 2 || !phase || (owner === 0) !== (phase === 'idle'))) ||
    (version !== 1 && version !== 2) ||
    result > 3 ||
    link > 4 ||
    program >= programStates.length ||
    mode > 2
  )
    throw new Error('Invalid scale state');
  const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  const targets = Array.from({ length: 4 }, (_, i) => view.getUint16(6 + i * 2, true));
  const validTarget = (target: number) => target >= 10 && target <= 1000;
  const valid = version === 1 ? targets.every(validTarget)
    : targets.every((target) => target === 0 || (mode === 1 && validTarget(target)));
  if (!valid)
    throw new Error('Invalid scale target');
  return {
    version,
    id,
    result,
    // Firmware before protocol 2 had a mode 2, program by weight. Newer firmware loads it as
    // volumetric, so the app shows it that way.
    mode: version === 1 && mode === 2 ? 0 : mode,
    link,
    programState: programStates[program],
    owner,
    phase,
    targets,
    grams: link === 3 ? view.getInt32(14, true) / 10 : null,
  };
}

type ScaleStatus = ReturnType<typeof decodeScale>;

function sameSettings(a: ScaleStatus, b: ScaleStatus) {
  return a.id === b.id && a.mode === b.mode && a.targets.every((t, i) => t === b.targets[i]);
}

export function scaleMonitor(
  initial: ScaleStatus,
  publish: (status: ScaleStatus & { monitorLost: boolean }) => void,
  read: () => Promise<ScaleStatus>,
) {
  let timer: ReturnType<typeof setTimeout>;
  let current = { ...initial, monitorLost: false };
  let checking: ReturnType<typeof setTimeout> | undefined;
  let removed = false;
  function cancelCheck() {
    clearTimeout(checking);
    checking = undefined;
  }
  function update(status?: ScaleStatus) {
    cancelCheck();
    clearTimeout(timer);
    current = status ? { ...status, monitorLost: false } : { ...current, grams: null, monitorLost: true };
    publish(current);
    if (status) timer = setTimeout(update, 1500);
  }
  update(initial);
  return {
    async update(status?: ScaleStatus) {
      if (removed) return;
      // Home Assistant keeps the last BLE ID (even 0). Confirm settings as well as the
      // opaque ID so a delayed packet cannot undo a save or renew the freshness timer.
      if (status && !sameSettings(status, current)) {
        if ((!status.id && current.id) || checking !== undefined) return;
        const check = setTimeout(cancelCheck, 1500);
        checking = check;
        try {
          const confirmed = await read();
          if (checking !== check || !sameSettings(confirmed, status)) return;
          status = confirmed;
        } catch {
          return; // An unconfirmed packet must not extend the freshness deadline.
        } finally {
          if (checking === check) cancelCheck();
        }
      }
      update(status);
      return status;
    },
    saved({ id, result, mode, targets }: ScaleStatus) {
      cancelCheck();
      // A settings read confirms the write, not the health of the notification stream.
      current = { ...current, id, result, mode, targets };
      if (mode === 0) current = { ...current, link: 0, grams: null };
      publish(current);
    },
    remove() {
      removed = true;
      cancelCheck();
      clearTimeout(timer);
    },
  };
}

export function scalePacket(id: number, mode: number, targets: number[]) {
  if (
    !Number.isInteger(id) ||
    id < 1 ||
    id > 255 ||
    !Number.isInteger(mode) ||
    mode < 0 ||
    mode >= scaleModes.length ||
    targets.length !== 4 ||
    targets.some((t) => !Number.isInteger(t) || (t !== 0 && (t < 10 || t > 1000)))
  )
    throw new Error('Invalid scale setting');
  return Uint8Array.of(1, id, mode, ...targets.flatMap((t) => [t & 255, t >> 8]));
}

export const programCommands = { cancel: 0, open: 1, arm: 2 } as const;

// Same 11-byte write as scalePacket, version 2. Only arm carries a target in tenths of a gram.
export function programPacket(id: number, command: keyof typeof programCommands, target = 0) {
  if (
    !Number.isInteger(id) ||
    id < 1 ||
    id > 255 ||
    !(command in programCommands) ||
    !Number.isInteger(target) ||
    (command === 'arm' ? target < 10 || target > 1000 : target !== 0)
  )
    throw new Error('Invalid program command');
  const packet = new Uint8Array(11);
  packet.set([2, id, programCommands[command], target & 255, target >> 8]);
  return packet;
}

// Byte 3 of the doses status: the flow meter calibration session.
export const calibrationStates = ['idle', 'armed', 'running', 'settling', 'saved', 'failed'] as const;

export function decodeDoses(bytes: Uint8Array) {
  const [version, id, result, calibration, group] = bytes;
  if (
    !((version === 1 && bytes.length === 17) || (version === 2 && bytes.length === 25)) ||
    result > 3 ||
    calibration >= calibrationStates.length ||
    group > 2
  )
    throw new Error('Invalid doses status');
  const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  const pulses = Array.from({ length: 4 }, (_, i) => {
    const high = version === 2 ? view.getUint16(17 + i * 2, true) : 0;
    return high * 65536 + view.getUint16(5 + i * 2, true);
  });
  return {
    id,
    result,
    calibration: calibrationStates[calibration],
    group,
    pulses,
    perLitre: [view.getUint16(13, true), view.getUint16(15, true)],
  };
}

export function dosesPacket(id: number, pulses: number[]) {
  if (
    !Number.isInteger(id) ||
    id < 1 ||
    id > 255 ||
    pulses.length !== 4 ||
    !pulses.some(Boolean) ||
    pulses.some((p) => !Number.isInteger(p) || p < 0 || p > 0xffffffff)
  )
    throw new Error('Invalid doses');
  if (pulses.some((p) => p > 0xffff))
    return Uint8Array.of(3, id, ...pulses.flatMap((p) => [p, p >>> 8, p >>> 16, p >>> 24]));
  return Uint8Array.of(1, id, ...pulses.flatMap((p) => [p & 255, p >> 8]));
}

// Cancel carries the group it ends (0 when none is known); arm needs group 1 or 2.
export function calibrationPacket(id: number, command: 'cancel' | 'arm', group: number) {
  if (
    !Number.isInteger(id) ||
    id < 1 ||
    id > 255 ||
    !Number.isInteger(group) ||
    group < (command === 'arm' ? 1 : 0) ||
    group > 2
  )
    throw new Error('Invalid calibration command');
  return Uint8Array.of(2, id, command === 'arm' ? 1 : 0, group);
}

export const outcomes = ['Finished', 'Stopped', 'Aborted'];

export function decodeShotRecord(view: DataView, at: number) {
  const u16 = (offset: number) => view.getUint16(at + offset, true);
  const group = view.getUint8(at + 14);
  const button = view.getUint8(at + 15);
  const outcome = view.getUint8(at + 16);
  const flags = view.getUint8(at + 17);
  if ((group !== 1 && group !== 2) || button > 4 || outcome > 2)
    throw new Error('Invalid shot record');
  const weight = view.getInt16(at + 26, true);
  return {
    seq: view.getUint32(at, true),
    unix: view.getUint32(at + 4, true),
    boot: u16(8),
    uptime: view.getUint32(at + 10, true),
    group,
    button,
    outcome,
    byWeight: !!(flags & 1),
    programming: !!(flags & 2),
    duration: u16(18),
    pulses: u16(20),
    targetPulses: u16(22),
    targetWeight: u16(24),
    weight: weight === -32768 ? null : weight,
    correction: view.getInt16(at + 28, true),
  };
}

export function decodeHistory(bytes: Uint8Array) {
  const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  const n = bytes[7];
  if (bytes.length < 8 || bytes[0] !== 1 || n > 8 || bytes.length !== 8 + n * 30)
    throw new Error('Invalid shot history');
  const records = Array.from({ length: n }, (_, i) => decodeShotRecord(view, 8 + i * 30));
  return { boot: view.getUint16(1, true), newest: view.getUint32(3, true), records };
}

export type ShotRecord = ReturnType<typeof decodeShotRecord>;

export function historyCursor(cursor: number) {
  if (!Number.isInteger(cursor) || cursor < 0 || cursor > 0xffffffff)
    throw new Error('Invalid history cursor');
  const packet = new Uint8Array(5);
  packet[0] = 1;
  new DataView(packet.buffer).setUint32(1, cursor, true);
  return packet;
}

// Pages through the records newer than cursor. The firmware keeps its cursor between reads,
// so every page sets it explicitly.
export async function readHistory(
  read: () => Promise<Uint8Array>,
  write: (packet: Uint8Array) => Promise<void>,
  cursor: number,
) {
  const records: ShotRecord[] = [];
  let page: ReturnType<typeof decodeHistory> | undefined;
  for (let i = 0; i < 8; i++) {
    await write(historyCursor(cursor));
    page = decodeHistory(await read());
    const last = page.records.at(-1);
    if (!last || last.seq <= cursor) break;
    records.push(...page.records.filter((r) => r.seq > cursor));
    cursor = last.seq;
    if (cursor >= page.newest) break;
  }
  return { boot: page!.boot, newest: page!.newest, records };
}

export const maxCycles = 10;

export function decodeBackflush(bytes: Uint8Array) {
  const [version, id, count, result] = bytes;
  if (bytes.length !== 4 || version !== 1 || count < 1 || count > maxCycles || result > 3)
    throw new Error('Invalid backflush settings');
  return { id, count, result };
}

export async function saveCycles(
  count: number,
  read: () => Promise<ReturnType<typeof decodeBackflush>>,
  write: (packet: Uint8Array) => Promise<void>,
) {
  if (!Number.isInteger(count) || count < 1 || count > maxCycles) throw new Error('Invalid count');
  const previous = await read();
  if (previous.count === count) return { ...previous, result: 0 };
  const id = (previous.id % 255) + 1;
  await write(Uint8Array.of(1, id, count));
  return waitForCommit(read, id, (reply) => reply.count === count);
}

// ATT acknowledges delivery before the controller has committed to flash.
export async function waitForCommit<T extends { id: number; result: number }>(
  read: () => Promise<T>,
  id: number,
  matches: (reply: T) => boolean,
) {
  for (let attempt = 0; attempt < 20; attempt++) {
    const reply = await read();
    if (reply.id === id && (reply.result || matches(reply))) return reply;
    await new Promise((resolve) => setTimeout(resolve, 100));
  }
  throw new Error('Unconfirmed write');
}

// The machine's own refusal is worth showing; a Bluetooth library error (it has an errorCode) is not.
export function errorText(e: unknown, fallback: string) {
  return e instanceof Error && !('errorCode' in e) ? e.message : fallback;
}
export const machineName = /^BrewPilot-(S27|M29)-[0-9A-F]{12}$/;

export const buttons = [
  'Left single',
  'Left double',
  'Right single',
  'Right double',
  'Continuous',
  'Continuous held',
  'Backflush',
  'None',
];
const targets = ['Off', 'Group 1', 'Group 2', 'Hot water'];

export function decode(bytes: Uint8Array) {
  const [version, flags, first, second, targetAndWarnings, cycle1, cycle2, model] = bytes;
  const target = targetAndWarnings & 0x1f;
  const cycleLimit = version === 1 ? maxCycles : 255;
  if (
    bytes.length !== 20 ||
    (version !== 1 && version !== 2) ||
    first >= buttons.length ||
    second >= buttons.length ||
    target >= targets.length ||
    cycle1 > cycleLimit ||
    cycle2 > cycleLimit ||
    (model !== 1 && model !== 2)
  ) {
    throw new Error('Unsupported BrewPilot state');
  }
  const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  return {
    model: model === 1 ? 'Rancilio S27' : 'La Cimbali M29 Select',
    filling: !!(flags & 1),
    boilerFillWarning: !!(targetAndWarnings & 0x80),
    pump: !!(flags & 2),
    tea: !!(flags & 4),
    meters: !!(flags & 128),
    programming: targets[target],
    uptime: view.getUint32(16, true),
    groups: [first, second].map((button, i) => ({
      enabled: !!(flags & (32 << i)),
      extracting: !!(flags & (8 << i)),
      noFlow: !!(targetAndWarnings & (0x20 << i)),
      taring: !!(flags & (32 << i)) && !(flags & (8 << i)) && !bytes[5 + i] && button <= 4,
      settling: false,
      button: buttons[button],
      cycle: bytes[5 + i],
      pulses: view.getUint16(8 + i * 4, true),
      target: view.getUint16(10 + i * 4, true),
    })),
  };
}

export type Snapshot = ReturnType<typeof decode>;

export function withScalePhase(state: Snapshot, balance?: ScaleStatus, doses?: ReturnType<typeof decodeDoses>): Snapshot {
  return {
    ...state,
    groups: state.groups.map((g, i) => {
      if (balance?.owner === i + 1)
        return { ...g, taring: balance.phase === 'taring', settling: balance.phase === 'settling' };
      if (balance?.owner === 0) return { ...g, taring: false };
      // The other group can tare independently even when the activity slot belongs to this owner.
      if (balance?.owner !== undefined) return g;
      // Older machines reserve the same button during tare and after valve closure.
      if (g.taring && (balance?.programState === 'saving' ||
          (doses?.calibration === 'settling' && doses.group === i + 1)))
        return { ...g, taring: false, settling: true };
      return g;
    }),
  };
}

// A notification may end inside a UTF-8 code point or contain several lines.
export function logReader() {
  const decoder = new TextDecoder();
  const pending: number[] = [];
  return (bytes: Uint8Array) => {
    const lines: string[] = [];
    for (const byte of bytes) {
      if (byte !== 10) pending.push(byte);
      if (byte === 10 || pending.length === 1024) {
        lines.push(decoder.decode(Uint8Array.from(pending)).replace(/\r$/, ''));
        pending.length = 0;
      }
    }
    return lines;
  };
}
