import type { Characteristic } from 'react-native-ble-plx';
import { afterEach, expect, onTestFinished, test, vi } from 'vitest';
import { network, networkConfig, networkPayload } from '@/ble/protocol';
import { type NetworkStatus, watchNetwork } from '@/ble/watch-network';
import { assert } from '@/test/assert';

afterEach(() => { vi.useRealTimers(); });

type NetworkDevice = Parameters<typeof watchNetwork>[0];

const characteristic = (part: Partial<Characteristic>) => part as Characteristic;
const encode = (bytes: number[]) => characteristic({ value: Buffer.from(bytes).toString('base64') });
const off = [1, 0, 0, 0, 0, 0, 0];
const home = [1, 1, 0, 0, ...Buffer.from('Home\0\0\0')];

// Watches a machine that confirms every save. saved runs after the last packet.
async function watch({ readConfig, readStatus = () => {}, saved }: {
  readConfig: () => number[];
  readStatus?: () => void;
  saved: () => void;
}) {
  const controller = new AbortController();
  onTestFinished(() => controller.abort());
  const ready = Promise.withResolvers<undefined>();
  let id = 7;
  const device: NetworkDevice = {
    async readCharacteristicForService(_service, characteristic) {
      if (characteristic === networkConfig) return encode(readConfig());
      readStatus();
      return encode([1, id, 0, 0]);
    },
    async writeCharacteristicWithResponseForService(_service, _characteristic, packet) {
      const chunk = Buffer.from(packet, 'base64');
      id = chunk[1];
      if (chunk[2] & 0x80) saved();
      return characteristic({});
    },
  };
  let state: NetworkStatus | null | undefined;
  watchNetwork(device, controller.signal, (job) => job(), () => false, (update) => {
    state = typeof update === 'function' ? update(state) : update;
    ready.resolve(undefined);
  });
  await ready.promise;
  return { controller, state: () => { assert.exists(state); return state; } };
}

// Commits a save, then answers the read-back with configRead.
async function saveThenRead(configRead: (controller: AbortController) => void) {
  let committed = false;
  const { controller, state } = await watch({
    readConfig() {
      if (committed) configRead(controller);
      return off;
    },
    saved: () => { committed = true; },
  });
  return { message: await state().save(Uint8Array.of(0)), state };
}

test('settings are shown even if the first status read fails', async () => {
  const controller = new AbortController();
  onTestFinished(() => controller.abort());
  const published = Promise.withResolvers<NetworkStatus | null | undefined>();
  const device: NetworkDevice = {
    async readCharacteristicForService(_service, characteristic) {
      if (characteristic !== networkConfig) throw new Error('read failed');
      return encode(off);
    },
    async writeCharacteristicWithResponseForService() {
      throw new Error('unexpected write');
    },
  };
  watchNetwork(device, controller.signal, (job) => job(), () => false, (update) => {
    published.resolve(typeof update === 'function' ? update(undefined) : update);
  });
  const status = await published.promise;
  assert.exists(status);
  const { link, config, configFailed } = status;
  assert.isDefined(config);
  assert.deepStrictEqual([link, config.ssid, configFailed], [null, '', false]);
});

test('a retained form gets fresh endpoints only after reading the new connection’s settings', async () => {
  const controller = new AbortController();
  onTestFinished(() => controller.abort());
  const configRead = Promise.withResolvers<Characteristic>();
  const published = Promise.withResolvers<undefined>();
  const previous: NetworkStatus = {
    config: { ssid: 'Home', host: '', port: 0, username: '', tls: false, wifiPassword: true, mqttPassword: false },
    configFailed: false, unavailable: 'reading', link: null,
    reload: vi.fn(async () => {}), save: vi.fn(async () => ''),
  };
  let state = previous;
  const device: NetworkDevice = {
    async readCharacteristicForService(_service, characteristic) {
      return characteristic === networkConfig ? await configRead.promise : encode([1, 7, 0, 0]);
    },
    async writeCharacteristicWithResponseForService() { throw new Error('unexpected write'); },
  };
  watchNetwork(device, controller.signal, (job) => job(), () => false, (update) => {
    const next = typeof update === 'function' ? update(state) : update;
    assert.exists(next);
    state = next;
    published.resolve(undefined);
  });
  await settle();
  assert.strictEqual(state, previous);
  assert.strictEqual(state.unavailable, 'reading');

  configRead.resolve(encode(home));
  await published.promise;
  assert.strictEqual(state.unavailable, undefined);
  assert.strictEqual(state.configFailed, false);
  assert.notStrictEqual(state.reload, previous.reload);
  assert.notStrictEqual(state.save, previous.save);
});

test('a save counts only once its settings were read back', async () => {
  const { message } = await saveThenRead(() => {});
  assert.strictEqual(message, '');
});

test('a committed save whose settings cannot be read is not reported as saved', async () => {
  let reads = 0;
  const { message, state } = await saveThenRead(() => { reads++; throw new Error('read failed'); });
  assert.match(message, /accepted.*could not be read back/);
  assert.strictEqual(reads, 3);
  assert.strictEqual(state().configFailed, true);
});

test('a disconnect after the commit is not reported as saved', async () => {
  const { message } = await saveThenRead((controller) => { controller.abort(); throw new Error('disconnected'); });
  assert.match(message, /accepted.*could not be read back/);
});

// Lets pending promises settle while the timers are mocked.
async function settle() {
  for (let i = 0; i < 20; i++) await new Promise((resolve) => setImmediate(resolve));
}

// The first status read after the last packet fails. The machine stores the change 50 ms after that packet.
async function saveUnconfirmed(packet: Uint8Array, readConfig: (stored: boolean) => number[], disconnect = false) {
  vi.useFakeTimers({ toFake: ['setTimeout', 'clearTimeout'] });
  let stored = false;
  let failing = false;
  const { controller, state } = await watch({
    readConfig: () => readConfig(stored),
    readStatus() {
      if (!failing) return;
      failing = false;
      throw new Error('read failed');
    },
    saved() {
      failing = true;
      setTimeout(() => { stored = true; }, 50);
    },
  });
  const saving = state().save(packet);
  await settle();
  if (disconnect) controller.abort();
  for (let ms = 0; ms < 2000 && !disconnect; ms += 50) {
    vi.advanceTimersByTime(50);
    await settle();
  }
  return { message: await saving, state: state() };
}

test('an unconfirmed save shows what the machine stored', async () => {
  const packet = networkPayload({ host: '', mode: 'wifi', mqttPassword: '', port: '0', ssid: 'Home', username: '', wifiPassword: 'x'.repeat(8) });
  const { message, state } = await saveUnconfirmed(packet, (stored) => stored ? home : off);
  assert.match(message, /not confirmed/);
  assert.isDefined(state.config);
  assert.deepStrictEqual([state.config.ssid, state.config.wifiPassword, state.configFailed, state.link], ['Home', true, false, null]);
});

test('a disconnect ends the wait after an unconfirmed save', async () => {
  let reads = 0;
  const { message } = await saveUnconfirmed(networkPayload(null), () => { reads++; return home; }, true);
  assert.match(message, /not confirmed/);
  assert.strictEqual(reads, 1);
});

test('an unconfirmed forget shows that the settings are gone', async () => {
  const { message, state } = await saveUnconfirmed(networkPayload(null), (stored) => stored ? off : home);
  assert.match(message, /not confirmed/);
  assert.isDefined(state.config);
  assert.deepStrictEqual([state.config.ssid, state.configFailed], ['', false]);
});

test('an unconfirmed save leaves the settings unknown if they cannot be read either', async () => {
  const { message, state } = await saveUnconfirmed(networkPayload(null), (stored) => {
    if (stored) throw new Error('read failed');
    return home;
  });
  assert.match(message, /not confirmed/);
  assert.deepStrictEqual([state.config, state.configFailed], [undefined, true]);
});

test('disconnect during the first settings packet stops the save and queued reload', async () => {
  const controller = new AbortController();
  const { signal } = controller;
  onTestFinished(() => controller.abort());
  const ready = Promise.withResolvers<undefined>();
  const writing = Promise.withResolvers<undefined>();
  const finishWrite = Promise.withResolvers<undefined>();
  const writes: number[][] = [];
  const reads: string[] = [];
  const device: NetworkDevice = {
    async readCharacteristicForService(_service, characteristic) {
      reads.push(characteristic);
      return encode(characteristic === networkConfig ? off : [1, 7, 0, 0]);
    },
    async writeCharacteristicWithResponseForService(_service, uuid, packet) {
      assert.strictEqual(uuid, network);
      writes.push([...Buffer.from(packet, 'base64')]);
      writing.resolve(undefined);
      await finishWrite.promise;
      return characteristic({});
    },
  };
  let tail: Promise<unknown> = Promise.resolve();
  let pending = 0;
  const enqueue = <T>(job: () => Promise<T>) => {
    pending++;
    const run = tail.then(() => { signal.throwIfAborted(); return job(); }).finally(() => pending--);
    tail = run.catch(() => {});
    return run;
  };
  let publications = 0;
  let state: NetworkStatus | null | undefined;
  watchNetwork(device, signal, enqueue, () => pending > 0, (update) => {
    publications++;
    state = typeof update === 'function' ? update(state) : update;
    ready.resolve(undefined);
  });
  await ready.promise;
  const latest = () => { assert.exists(state); return state; };
  const payload = Uint8Array.from({ length: 18 }, (_, i) => i + 11);
  const saving = latest().save(payload);
  await writing.promise;
  const reloading = latest().reload();
  assert.strictEqual(pending, 2);
  assert.deepStrictEqual(reads, [networkConfig, network, network]);
  controller.abort();
  finishWrite.resolve(undefined);

  assert.match(await saving, /Save not confirmed/);
  await expect(reloading).rejects.toMatchObject({ name: 'AbortError' });
  assert.deepStrictEqual(writes, [[1, 8, 0, ...payload.subarray(0, 17)]]);
  assert.deepStrictEqual(reads, [networkConfig, network, network]);
  assert.strictEqual(publications, 1);
});
