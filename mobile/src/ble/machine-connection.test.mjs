import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import test from 'node:test';
import { commandCharacteristic } from '@/ble/machine-commands';
import { MachineConnection } from '@/ble/machine-connection';
import { firmwareControl, firmwareData } from '@/ble/ota';
import { infoId, logs, network, networkConfig, newestProtocol, scaleActivity, telemetry } from '@/ble/protocol';
import { bleInstall } from '@/lib/ble-install';
import { createCommandRouter } from '@/lib/machine-commands';

const id = '0001ABCDEF23';
const advertised = `BrewPilot-S27-${id}`;
const info = { protocol: newestProtocol, machine: 'rancilio-s27', pcb: '0.3', firmware: 'v1.0.0', id, name: 'Bar' };
const status = Uint8Array.of(2, 0, 7, 7, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
const activity = Uint8Array.of(2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
const hello = Uint8Array.of(2, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0);
const value = (bytes) => ({ value: Buffer.from(bytes).toString('base64') });
const json = (data) => Buffer.from(JSON.stringify(data));

// Only setTimeout and setInterval are mocked, so this lets pending promises settle.
async function settle() {
  for (let i = 0; i < 20; i++) await new Promise((resolve) => setImmediate(resolve));
}

function setup(t, { selection = { id }, allowed = true, board = info, values = {}, state = 'PoweredOn', without = [], extra = [] } = {}) {
  t.mock.timers.enable({ apis: ['setTimeout', 'setInterval'] });
  const controller = new AbortController();
  t.after(() => controller.abort());
  const events = [];
  const monitors = new Map();
  const calls = { cancelled: 0, removed: 0, scansStopped: 0 };
  const stored = { [infoId]: json(board), [telemetry]: status, [scaleActivity]: activity, [commandCharacteristic]: hello, ...values };
  const subscription = () => ({ remove: () => { calls.removed++; } });
  const radio = {};
  const device = {
    localName: advertised,
    mtu: 247,
    connect: async () => device,
    onDisconnected(listener) { radio.disconnect = listener; return subscription(); },
    discoverAllServicesAndCharacteristics: async () => device,
    characteristicsForService: async () =>
      [infoId, telemetry, scaleActivity, commandCharacteristic, logs, firmwareControl, firmwareData, ...extra]
        .filter((uuid) => !without.includes(uuid))
        .map((uuid) => ({ uuid: uuid.toUpperCase(), isReadable: true, isNotifiable: true,
          isWritableWithResponse: true, isWritableWithoutResponse: true })),
    async readCharacteristicForService(_service, uuid) {
      const result = stored[uuid];
      if (typeof result === 'function') return value(result());
      if (result instanceof Error) throw result;
      return value(result);
    },
    async writeCharacteristicWithResponseForService(_service, uuid, packet) { radio.write?.(uuid, Buffer.from(packet, 'base64')); },
    async writeCharacteristicWithoutResponseForService(_service, uuid, packet) { radio.write?.(uuid, Buffer.from(packet, 'base64')); },
    monitorCharacteristicForService(_service, uuid, listener) { monitors.set(uuid, listener); return subscription(); },
    async cancelConnection() { calls.cancelled++; },
  };
  const manager = {
    onStateChange(listener) { radio.state = listener; queueMicrotask(() => listener(state)); return subscription(); },
    async startDeviceScan(_services, _options, listener) { radio.found = listener; },
    async stopDeviceScan() { calls.scansStopped++; },
    async cancelTransaction() {},
  };
  const router = selection && createCommandRouter(selection.id);
  const installation = bleInstall((failure) => events.push(['install settled', failure]));
  t.after(installation.cancel);
  const on = Object.fromEntries(['scanning', 'seen', 'hasLogs', 'ready', 'updateOnly', 'status', 'activity',
    'activityLost', 'lines', 'network', 'installing', 'notice'].map((name) => [name, (...args) => events.push([name, ...args])]));
  on.failed = (message, how) => { events.push(['failed', message, how]); controller.abort(); };
  const names = () => events.map(([name]) => name);
  const last = (name) => events.findLast(([event]) => event === name);
  const notify = (uuid, bytes) => monitors.get(uuid)(null, value(bytes));
  new MachineConnection(controller.signal, { selection, router, installation, on, knownName: () => undefined,
    platform: { android: false, allowed: async () => allowed, manager: () => manager } }).start();
  return { controller, events, names, last, monitors, notify, calls, radio, device, router, stored, installation };
}

async function connected(t, options) {
  const m = setup(t, options);
  await settle();
  m.radio.found(null, m.device);
  await settle();
  return m;
}

async function streaming(t, options) {
  const m = await connected(t, options);
  m.notify(telemetry, status);
  return m;
}

test('scanning without a selection reports machines and never connects', async (t) => {
  const m = setup(t, { selection: null });
  await settle();
  m.radio.found(null, m.device);
  m.radio.found(null, { localName: 'Other' });
  t.mock.timers.tick(1000);
  await settle();
  assert.deepEqual(m.events, [['seen', id, advertised], ['scanning']]);
  m.controller.abort();
  assert.equal(m.calls.scansStopped, 1);
  t.mock.timers.tick(5000);
  assert.equal(m.events.length, 2);
});

test('a machine is ready before its first status, then streams', async (t) => {
  const m = await connected(t);
  assert.deepEqual(m.names(), ['seen', 'seen', 'hasLogs', 'network']);
  assert.equal(m.last('network')[1], null); // This machine offers no network settings.
  m.notify(scaleActivity, activity); // Ignored until the first status.
  m.notify(telemetry, status);
  assert.deepEqual(m.names().slice(4), ['activity', 'ready', 'status']);
  const [, board] = m.last('ready');
  assert.deepEqual([board.id, board.name, typeof board.install], [id, 'Bar', 'function']);
  assert.equal(m.last('status')[2], 'Bar');

  m.notify(telemetry, status);
  assert.equal(m.names().filter((name) => name === 'ready').length, 1);

  m.notify(logs, Buffer.from('[BREW] [loop] Started\nplain\n'));
  assert.deepEqual(m.last('lines')[1].map(({ source, text }) => [source, text]), [['BREW', 'Started'], ['Other', 'plain']]);

  t.mock.timers.tick(1500);
  assert.equal(m.names().at(-1), 'activityLost');
});

test('network settings found after a reconnect are no longer missing, known ones stay', async (t) => {
  const m = await connected(t, { extra: [network, networkConfig] });
  const [, update] = m.events.find(([name]) => name === 'network');
  const known = { link: null };
  assert.deepEqual([update(null), update(undefined), update(known)], [undefined, undefined, known]);
});

test('commands go through the router until the connection ends', async (t) => {
  const m = await streaming(t);
  m.radio.write = (uuid, frame) => {
    assert.equal(uuid, commandCharacteristic);
    m.stored[commandCharacteristic] = Uint8Array.of(...frame.subarray(0, 10), 0, 42);
  };
  assert.deepEqual([...await m.router.request(1, Uint8Array.of())], [42]);
  m.radio.disconnect();
  await assert.rejects(m.router.request(1, Uint8Array.of()), /No command connection/);
});

test('silence fails the attempt once and cleans up', async (t) => {
  const m = await streaming(t);
  t.mock.timers.tick(3999);
  assert.equal(m.last('failed'), undefined);
  m.notify(telemetry, status); // Each status restarts the limit.
  t.mock.timers.tick(3999);
  assert.equal(m.last('failed'), undefined);
  t.mock.timers.tick(1);
  assert.deepEqual(m.last('failed'), ['failed', 'Machine updates stopped. Reconnect to resume.', { retry: true, installed: false }]);
  assert.equal(m.calls.cancelled, 1);
  assert.equal(m.calls.removed, 5); // Adapter state, disconnect, status, logs, activity.

  const count = m.events.length;
  m.radio.disconnect();
  m.notify(telemetry, status);
  m.notify(scaleActivity, activity);
  m.notify(logs, Buffer.from('late\n'));
  t.mock.timers.tick(60000);
  assert.equal(m.events.length, count);
});

test('a lost connection is worth a retry', async (t) => {
  const m = await streaming(t);
  m.radio.disconnect();
  assert.deepEqual(m.last('failed'), ['failed', 'Connection lost. Reconnect to resume.', { retry: true, installed: false }]);
});

const denied = (attErrorCode) => Object.assign(new Error('denied'), { attErrorCode });
for (const [name, options, message, retry] of [
  ['another machine ID', { board: { ...info, id: '0001ABCDEF24' } }, /identity changed/, false],
  ['newer firmware', { board: { ...info, protocol: newestProtocol + 1 } }, /newer than this app/, false],
  ['firmware too old to update', { board: { ...info, protocol: 1 } }, /too old/, false],
  ['unreadable info', { values: { [infoId]: new Error('read') } }, /information unavailable/, true],
  ['missing info', { without: [infoId] }, /information is missing/, false],
  ['missing commands', { without: [commandCharacteristic] }, /commands are missing/, false],
  ['rejected pairing', { values: { [telemetry]: denied(5) } }, /pairing did not complete/, false],
  ['invalid activity', { values: { [scaleActivity]: Uint8Array.of(9) } }, /Incompatible machine activity/, false],
  ['invalid command session', { values: { [commandCharacteristic]: Uint8Array.of(9) } }, /commands unavailable/, false],
]) {
  test(`refuses ${name}`, async (t) => {
    const m = await connected(t, options);
    const [, text, how] = m.last('failed');
    assert.match(text, message);
    assert.equal(how.retry, retry);
    assert.equal(m.last('ready'), undefined);
    assert.equal(m.calls.cancelled, 1);
  });
}

test('refuses a status from another machine model', async (t) => {
  const m = await connected(t);
  m.notify(telemetry, status.with(7, 2));
  assert.match(m.last('failed')[1], /does not match its status/);
  assert.equal(m.last('ready'), undefined);
});

test('missing permission is final, Bluetooth being off is not', async (t) => {
  await t.test('permission', async (t) => {
    const m = setup(t, { allowed: false });
    await settle();
    assert.match(m.last('failed')[1], /Allow Bluetooth access/);
    assert.equal(m.last('failed')[2].retry, false);
  });
  await t.test('off', async (t) => {
    const m = setup(t, { state: 'PoweredOff' });
    await settle();
    assert.match(m.last('failed')[1], /Turn on Bluetooth/);
    assert.equal(m.last('failed')[2].retry, true);
  });
});

test('older firmware is offered only the update, without a status limit', async (t) => {
  const { id: _, ...old } = { ...info, protocol: 2 };
  const m = await connected(t, { board: old, values: { [firmwareControl]: Uint8Array.of(0) } });
  const [, board] = m.last('updateOnly');
  assert.deepEqual([board.id, board.updateOnly, typeof board.install], [id, true, 'function']);
  assert.equal(m.last('ready'), undefined);
  const { release } = firmware(t);
  await assert.rejects(board.install({ ...release, digest: 'sha256:0' }), /verification failed/);
  t.mock.timers.tick(60000);
  assert.equal(m.last('failed'), undefined);
});

function firmware(t) {
  const image = new Uint8Array(0x160 + 100);
  image[0] = 0xe9;
  image.set(Buffer.from('BrewPilot image: machine=rancilio-s27 pcb=0.3'), 0x120);
  const release = { version: 'v1.1.0', url: 'image', signatureUrl: 'signature', size: image.length,
    digest: `sha256:${createHash('sha256').update(image).digest('hex')}` };
  t.mock.method(globalThis, 'fetch', async (url) => ({ ok: true,
    arrayBuffer: async () => (url === 'image' ? image : new Uint8Array(64)).slice().buffer }));
  return { image, release };
}

function updateStatus(phase, result, received, size) {
  const bytes = Buffer.alloc(12);
  bytes.set([1, phase, result]);
  bytes.writeUInt32LE(received, 4);
  bytes.writeUInt32LE(size, 8);
  return bytes;
}

test('the disconnect after an update reports the restart, not a lost connection', async (t) => {
  const { image, release } = firmware(t);
  const m = await streaming(t);
  let received = 0;
  m.radio.write = (uuid, packet) => { if (uuid === firmwareData) received = packet.readUInt32LE() + packet.length - 4; };
  m.stored[firmwareControl] = () => received === image.length
    ? updateStatus(3, 10, received, image.length) : updateStatus(2, 0, received, image.length);
  await m.last('ready')[1].install(release);
  const phases = m.events.filter(([name]) => name === 'installing').map(([, progress]) => progress.phase);
  assert.deepEqual([phases[0], phases[1], phases.at(-1)], ['download', 'waiting', 'installed']);
  assert.equal(m.installation.pending.version, 'v1.1.0');
  m.radio.disconnect();
  assert.match(m.last('failed')[1], /Firmware installed/);
  assert.deepEqual(m.last('failed')[2], { retry: true, installed: true });
});

test('a rejected download leaves the connection usable', async (t) => {
  const { release } = firmware(t);
  const m = await streaming(t);
  t.mock.timers.tick(3000);
  await assert.rejects(m.last('ready')[1].install({ ...release, digest: 'sha256:0' }), /verification failed/);
  assert.deepEqual(m.last('installing'), ['installing', undefined]);
  assert.equal(m.last('failed'), undefined);
  t.mock.timers.tick(3999); // The limit starts again.
  assert.equal(m.last('failed'), undefined);
  t.mock.timers.tick(1);
  assert.match(m.last('failed')[1], /updates stopped/);
});
