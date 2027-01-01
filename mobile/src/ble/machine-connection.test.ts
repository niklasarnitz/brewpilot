import { createHash } from 'node:crypto';
import type { BleManager, Characteristic, Device, State } from 'react-native-ble-plx';
import { afterEach, describe, expect, onTestFinished, test, vi } from 'vitest';
import type { Board, Release } from '@/ble/firmware';
import { commandCharacteristic } from '@/ble/machine-commands';
import { MachineConnection } from '@/ble/machine-connection';
import { firmwareControl, firmwareData } from '@/ble/ota';
import { infoId, logs, network, networkConfig, newestProtocol, scaleActivity, telemetry } from '@/ble/protocol';
import type { NetworkStatus } from '@/ble/watch-network';
import { bleInstall } from '@/lib/ble-install';
import { createCommandRouter } from '@/lib/machine-commands';
import { assert } from '@/test/assert';

afterEach(() => { vi.useRealTimers(); });

const id = '0001ABCDEF23';
const advertised = `BrewPilot-S27-${id}`;
const info: Board = { protocol: newestProtocol, machine: 'rancilio-s27', pcb: '0.3', firmware: 'v1.0.0', id, name: 'Bar' };
const status = Uint8Array.of(2, 0, 7, 7, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
const activity = Uint8Array.of(3, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
const hello = Uint8Array.of(2, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0);
const characteristic = (part: Partial<Characteristic>) => part as Characteristic;
const value = (bytes: Uint8Array) => characteristic({ value: Buffer.from(bytes).toString('base64') });
const json = (data: Partial<Board>) => Buffer.from(JSON.stringify(data));

type On = ConstructorParameters<typeof MachineConnection>[1]['on'];
type Event = ['install settled', string] | { [K in keyof On]: [K, ...Parameters<On[K]>] }[keyof On];
type Options = {
  allowed?: boolean;
  board?: Partial<Board>;
  extra?: string[];
  selection?: { id: string } | null;
  state?: `${State}`;
  values?: Record<string, Error | Uint8Array>;
  without?: string[];
};

// Only setTimeout and setInterval are mocked, so this lets pending promises settle.
async function settle() {
  for (let i = 0; i < 20; i++) await new Promise((resolve) => setImmediate(resolve));
}

function setup({ selection = { id }, allowed = true, board = info, values = {}, state = 'PoweredOn', without = [], extra = [] }: Options = {}) {
  vi.useFakeTimers({ toFake: ['setTimeout', 'clearTimeout', 'setInterval', 'clearInterval'] });
  const controller = new AbortController();
  onTestFinished(() => controller.abort());
  const events: Event[] = [];
  const monitors = new Map<string, Parameters<Device['monitorCharacteristicForService']>[2]>();
  const calls = { cancelled: 0, removed: 0, scansStopped: 0 };
  const stored: Record<string, (() => Uint8Array) | Error | Uint8Array> = {
    [infoId]: json(board), [telemetry]: status, [scaleActivity]: activity, [commandCharacteristic]: hello, ...values,
  };
  const subscription = () => ({ remove: () => { calls.removed++; } });
  const radio = {
    disconnect: (): void => assert.fail('not connected'),
    found: (_device: Partial<Device>): void => assert.fail('not scanning'),
    write: (_uuid: string, _packet: Buffer) => {},
  };
  const write = async (_service: string, uuid: string, packet: string) => {
    radio.write(uuid, Buffer.from(packet, 'base64'));
    return characteristic({});
  };
  const fakeDevice: Partial<Device> = {
    localName: advertised,
    mtu: 247,
    connect: async () => device,
    onDisconnected(listener) { radio.disconnect = () => listener(null, device); return subscription(); },
    discoverAllServicesAndCharacteristics: async () => device,
    characteristicsForService: async () =>
      [infoId, telemetry, scaleActivity, commandCharacteristic, logs, firmwareControl, firmwareData, ...extra]
        .filter((uuid) => !without.includes(uuid))
        .map((uuid) => characteristic({ uuid: uuid.toUpperCase(), isReadable: true, isNotifiable: true,
          isWritableWithResponse: true, isWritableWithoutResponse: true })),
    async readCharacteristicForService(_service, uuid) {
      const result = stored[uuid];
      if (typeof result === 'function') return value(result());
      if (result instanceof Error) throw result;
      return value(result);
    },
    writeCharacteristicWithResponseForService: write,
    writeCharacteristicWithoutResponseForService: write,
    monitorCharacteristicForService(_service, uuid, listener) { monitors.set(uuid, listener); return subscription(); },
    async cancelConnection() { calls.cancelled++; return device; },
  };
  const device = fakeDevice as Device;
  const manager: Partial<BleManager> = {
    onStateChange(listener) {
      // eslint-disable-next-line @typescript-eslint/no-unsafe-enum-assignment -- The enum itself needs the native module. `${State}` checks the name.
      queueMicrotask(() => listener(state as State));
      return subscription();
    },
    async startDeviceScan(_services, _options, listener) { radio.found = (device) => { listener(null, device as Device); }; },
    async stopDeviceScan() { calls.scansStopped++; },
    async cancelTransaction() {},
  };
  const router = selection ? createCommandRouter(selection.id) : undefined;
  const installation = bleInstall((failure) => events.push(['install settled', failure]));
  onTestFinished(installation.cancel);
  const on: On = {
    scanning: (...args) => events.push(['scanning', ...args]),
    seen: (...args) => events.push(['seen', ...args]),
    hasLogs: (...args) => events.push(['hasLogs', ...args]),
    ready: (...args) => events.push(['ready', ...args]),
    updateOnly: (...args) => events.push(['updateOnly', ...args]),
    status: (...args) => events.push(['status', ...args]),
    activity: (...args) => events.push(['activity', ...args]),
    activityLost: (...args) => events.push(['activityLost', ...args]),
    lines: (...args) => events.push(['lines', ...args]),
    network: (...args) => events.push(['network', ...args]),
    installing: (...args) => events.push(['installing', ...args]),
    notice: (...args) => events.push(['notice', ...args]),
    failed: (...args) => { events.push(['failed', ...args]); controller.abort(); },
  };
  const names = () => events.map(([name]) => name);
  const all = <K extends Event[0]>(name: K) =>
    events.filter((event): event is Extract<Event, [K, ...unknown[]]> => event[0] === name);
  // The last event with this name, which must exist.
  function last<K extends Event[0]>(name: K) {
    const event = all(name).at(-1);
    assert.isDefined(event, name);
    return event;
  }
  function notify(uuid: string, bytes: Uint8Array) {
    const listener = monitors.get(uuid);
    assert.isDefined(listener, uuid);
    listener(null, value(bytes));
  }
  new MachineConnection(controller.signal, { selection: selection ?? undefined, router, installation, on, knownName: () => undefined,
    platform: { android: false, allowed: async () => allowed, manager: () => manager as BleManager } }).start();
  // Installs through the board of the last 'ready'.
  function install(release: Release) {
    const [, board] = last('ready');
    assert.isDefined(board.install);
    return board.install(release);
  }
  return { controller, events, names, all, last, notify, calls, radio, device, router, stored, installation, install };
}

async function connected(options?: Options) {
  const m = setup(options);
  await settle();
  m.radio.found(m.device);
  await settle();
  return m;
}

async function streaming(options?: Options) {
  const m = await connected(options);
  m.notify(telemetry, status);
  return m;
}

test('scanning without a selection reports machines and never connects', async () => {
  const m = setup({ selection: null });
  await settle();
  m.radio.found(m.device);
  m.radio.found({ localName: 'Other' });
  vi.advanceTimersByTime(1000);
  await settle();
  assert.deepStrictEqual(m.events, [['seen', id, advertised], ['scanning']]);
  m.controller.abort();
  assert.strictEqual(m.calls.scansStopped, 1);
  vi.advanceTimersByTime(5000);
  assert.strictEqual(m.events.length, 2);
});

test('a machine is ready before its first status, then streams', async () => {
  const m = await connected();
  assert.deepStrictEqual(m.names(), ['seen', 'seen', 'hasLogs', 'network']);
  const [, missing] = m.last('network');
  assert.ok(typeof missing === 'function');
  assert.strictEqual(missing(undefined), null); // This machine offers no network settings.
  m.notify(scaleActivity, activity); // Ignored until the first status.
  m.notify(telemetry, status);
  assert.deepStrictEqual(m.names().slice(4), ['activity', 'ready', 'status']);
  const [, board] = m.last('ready');
  assert.deepStrictEqual([board.id, board.name, typeof board.install], [id, 'Bar', 'function']);
  assert.strictEqual(m.last('status')[2], 'Bar');

  m.notify(telemetry, status);
  assert.strictEqual(m.names().filter((name) => name === 'ready').length, 1);

  m.notify(logs, Buffer.from('[BREW] [loop] Started\nplain\n'));
  assert.deepStrictEqual(m.last('lines')[1].map(({ source, text }) => [source, text]), [['BREW', 'Started'], ['Other', 'plain']]);

  vi.advanceTimersByTime(1500);
  assert.strictEqual(m.names().at(-1), 'activityLost');
});

test('network settings found after a reconnect wait for fresh settings, known ones stay mounted', async () => {
  const m = await connected({ extra: [network, networkConfig] });
  const [, update] = m.all('network')[0];
  assert.ok(typeof update === 'function');
  const known: NetworkStatus = { link: 3, configFailed: false, reload: async () => {}, save: async () => '' };
  assert.deepStrictEqual([update(null), update(undefined), update(known)],
    [undefined, undefined, { ...known, unavailable: 'reading', link: null, tlsIssue: undefined }]);
});

test('missing network endpoints retain loaded settings and mark the previous endpoints unavailable', async () => {
  for (const extra of [[], [network], [networkConfig]]) {
    const m = await connected({ extra });
    const [, update] = m.last('network');
    assert.ok(typeof update === 'function');
    const known: NetworkStatus = {
      config: { ssid: 'Home', host: 'broker', port: 8883, username: 'user', tls: true, wifiPassword: true, mqttPassword: true },
      link: 2, tlsIssue: 'Certificate expired', configFailed: false, reload: async () => {}, save: async () => '',
    };
    assert.deepStrictEqual([update(null), update(undefined), update(known)],
      [null, null, { ...known, unavailable: 'missing', link: null, tlsIssue: undefined }]);
  }
});

test('commands go through the router until the connection ends', async () => {
  const m = await streaming();
  m.radio.write = (uuid, frame) => {
    assert.strictEqual(uuid, commandCharacteristic);
    m.stored[commandCharacteristic] = Uint8Array.of(...frame.subarray(0, 10), 0, 42);
  };
  assert.isDefined(m.router);
  assert.deepStrictEqual([...await m.router.request(1, Uint8Array.of())], [42]);
  m.radio.disconnect();
  await expect(m.router.request(1, Uint8Array.of())).rejects.toThrow(/No command connection/);
});

test('silence fails the attempt once and cleans up', async () => {
  const m = await streaming();
  vi.advanceTimersByTime(3999);
  assert.deepStrictEqual(m.all('failed'), []);
  m.notify(telemetry, status); // Each status restarts the limit.
  vi.advanceTimersByTime(3999);
  assert.deepStrictEqual(m.all('failed'), []);
  vi.advanceTimersByTime(1);
  assert.deepStrictEqual(m.last('failed'), ['failed', 'Machine updates stopped. Reconnect to resume.', { retry: true, installed: false }]);
  assert.strictEqual(m.calls.cancelled, 1);
  assert.strictEqual(m.calls.removed, 5); // Adapter state, disconnect, status, logs, activity.

  const count = m.events.length;
  m.radio.disconnect();
  m.notify(telemetry, status);
  m.notify(scaleActivity, activity);
  m.notify(logs, Buffer.from('late\n'));
  vi.advanceTimersByTime(60_000);
  assert.strictEqual(m.events.length, count);
});

test('a lost connection is worth a retry', async () => {
  const m = await streaming();
  m.radio.disconnect();
  assert.deepStrictEqual(m.last('failed'), ['failed', 'Connection lost. Reconnect to resume.', { retry: true, installed: false }]);
});

const denied = (attErrorCode: number) => Object.assign(new Error('denied'), { attErrorCode });
const refusals: [string, Options, RegExp, boolean][] = [
  ['another machine ID', { board: { ...info, id: '0001ABCDEF24' } }, /identity changed/, false],
  ['newer firmware', { board: { ...info, protocol: newestProtocol + 1 } }, /newer than this app/, false],
  ['firmware too old to update', { board: { ...info, protocol: 1 } }, /too old/, false],
  ['unreadable info', { values: { [infoId]: new Error('read') } }, /information unavailable/, true],
  ['missing info', { without: [infoId] }, /information is missing/, false],
  ['missing commands', { without: [commandCharacteristic] }, /commands are missing/, false],
  ['rejected pairing', { values: { [telemetry]: denied(5) } }, /pairing did not complete/, false],
  ['invalid activity', { values: { [scaleActivity]: Uint8Array.of(9) } }, /Incompatible machine activity/, false],
  ['invalid command session', { values: { [commandCharacteristic]: Uint8Array.of(9) } }, /commands unavailable/, false],
];
for (const [name, options, message, retry] of refusals) {
  test(`refuses ${name}`, async () => {
    const m = await connected(options);
    const [, text, how] = m.last('failed');
    assert.match(text, message);
    assert.strictEqual(how.retry, retry);
    assert.deepStrictEqual(m.all('ready'), []);
    assert.strictEqual(m.calls.cancelled, 1);
  });
}

test('refuses a status from another machine model', async () => {
  const m = await connected();
  m.notify(telemetry, status.with(7, 2));
  assert.match(m.last('failed')[1], /does not match its status/);
  assert.deepStrictEqual(m.all('ready'), []);
});

describe('missing permission is final, Bluetooth being off is not', () => {
  test('permission', async () => {
    const m = setup({ allowed: false });
    await settle();
    assert.match(m.last('failed')[1], /Allow Bluetooth access/);
    assert.strictEqual(m.last('failed')[2].retry, false);
  });
  test('off', async () => {
    const m = setup({ state: 'PoweredOff' });
    await settle();
    assert.match(m.last('failed')[1], /Turn on Bluetooth/);
    assert.strictEqual(m.last('failed')[2].retry, true);
  });
});

test('older firmware is offered only the update, without a status limit', async () => {
  const { id: _, ...old } = { ...info, protocol: 2 };
  const m = await connected({ board: old, values: { [firmwareControl]: Uint8Array.of(0) } });
  const [, board] = m.last('updateOnly');
  assert.deepStrictEqual([board.id, board.updateOnly, typeof board.install], [id, true, 'function']);
  assert.deepStrictEqual(m.all('ready'), []);
  const { release } = firmware();
  assert.isDefined(board.install);
  await expect(board.install({ ...release, digest: 'sha256:0' })).rejects.toThrow(/verification failed/);
  vi.advanceTimersByTime(60_000);
  assert.deepStrictEqual(m.all('failed'), []);
});

function firmware() {
  const image = new Uint8Array(0x160 + 100);
  image[0] = 0xE9;
  image.set(Buffer.from('BrewPilot image: machine=rancilio-s27 pcb=0.3'), 0x120);
  const release: Release = { version: 'v1.1.0', notes: '', url: 'image', signatureUrl: 'signature', size: image.length,
    digest: `sha256:${createHash('sha256').update(image).digest('hex')}` };
  vi.spyOn(globalThis, 'fetch').mockImplementation(async (url) =>
    new Response(url === 'image' ? image : new Uint8Array(64)));
  return { image, release };
}

function updateStatus(phase: number, result: number, received: number, size: number) {
  const bytes = Buffer.alloc(12);
  bytes.set([1, phase, result]);
  bytes.writeUInt32LE(received, 4);
  bytes.writeUInt32LE(size, 8);
  return bytes;
}

test('the disconnect after an update reports the restart, not a lost connection', async () => {
  const { image, release } = firmware();
  const m = await streaming();
  let received = 0;
  m.radio.write = (uuid, packet) => { if (uuid === firmwareData) received = packet.readUInt32LE() + packet.length - 4; };
  m.stored[firmwareControl] = () => received === image.length
    ? updateStatus(3, 10, received, image.length) : updateStatus(2, 0, received, image.length);
  await m.install(release);
  const phases = m.all('installing').map(([, progress]) => progress?.phase);
  assert.deepStrictEqual([phases[0], phases[1], phases.at(-1)], ['download', 'waiting', 'installed']);
  assert.strictEqual(m.installation.pending?.version, 'v1.1.0');
  m.radio.disconnect();
  assert.match(m.last('failed')[1], /Firmware installed/);
  assert.deepStrictEqual(m.last('failed')[2], { retry: true, installed: true });
});

test('a rejected download leaves the connection usable', async () => {
  const { release } = firmware();
  const m = await streaming();
  vi.advanceTimersByTime(3000);
  await expect(m.install({ ...release, digest: 'sha256:0' })).rejects.toThrow(/verification failed/);
  assert.deepStrictEqual(m.last('installing'), ['installing', undefined]);
  assert.deepStrictEqual(m.all('failed'), []);
  vi.advanceTimersByTime(3999); // The limit starts again.
  assert.deepStrictEqual(m.all('failed'), []);
  vi.advanceTimersByTime(1);
  assert.match(m.last('failed')[1], /updates stopped/);
});
