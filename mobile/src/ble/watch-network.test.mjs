import assert from 'node:assert/strict';
import test from 'node:test';
import { network, networkConfig, networkPayload } from '@/ble/protocol';
import { watchNetwork } from '@/ble/watch-network';

// Commits a save, then answers the read-back with configRead.
async function saveThenRead(t, configRead) {
  const controller = new AbortController();
  t.after(() => controller.abort());
  const ready = Promise.withResolvers();
  let id = 7;
  let committed = false;
  const device = {
    async readCharacteristicForService(_service, characteristic) {
      const bytes = [1, id, 0, 0];
      if (characteristic === networkConfig) {
        if (committed) configRead(controller);
        return { value: Buffer.from([1, 0, 0, 0, 0, 0, 0]).toString('base64') };
      }
      return { value: Buffer.from(bytes).toString('base64') };
    },
    async writeCharacteristicWithResponseForService(_service, _characteristic, packet) {
      id = Buffer.from(packet, 'base64')[1];
      committed = true;
    },
  };
  let state;
  watchNetwork(device, controller.signal, (job) => job(), () => false, (update) => {
    state = typeof update === 'function' ? update(state) : update;
    ready.resolve();
  });
  await ready.promise;
  return { message: await state.save(Uint8Array.of(0)), state: () => state };
}

test('settings are shown even if the first status read fails', async (t) => {
  const controller = new AbortController();
  t.after(() => controller.abort());
  const published = Promise.withResolvers();
  const device = {
    async readCharacteristicForService(_service, characteristic) {
      if (characteristic !== networkConfig) throw new Error('read failed');
      return { value: Buffer.from([1, 0, 0, 0, 0, 0, 0]).toString('base64') };
    },
  };
  watchNetwork(device, controller.signal, (job) => job(), () => false, published.resolve);
  const { link, config, configFailed } = await published.promise;
  assert.deepEqual([link, config.ssid, configFailed], [null, '', false]);
});

test('a save counts only once its settings were read back', async (t) => {
  const { message } = await saveThenRead(t, () => {});
  assert.equal(message, '');
});

test('a committed save whose settings cannot be read is not reported as saved', async (t) => {
  let reads = 0;
  const { message, state } = await saveThenRead(t, () => { reads++; throw new Error('read failed'); });
  assert.match(message, /accepted.*could not be read back/);
  assert.equal(reads, 3);
  assert.equal(state().configFailed, true);
});

test('a disconnect after the commit is not reported as saved', async (t) => {
  const { message } = await saveThenRead(t, (controller) => { controller.abort(); throw new Error('disconnected'); });
  assert.match(message, /accepted.*could not be read back/);
});

// Stores the change, then the first status read fails.
async function saveUnconfirmed(t, packet, readConfig) {
  const controller = new AbortController();
  t.after(() => controller.abort());
  const ready = Promise.withResolvers();
  const encode = (bytes) => ({ value: Buffer.from(bytes).toString('base64') });
  let id = 7;
  let stored = false;
  let failing = false;
  const device = {
    async readCharacteristicForService(_service, characteristic) {
      if (characteristic === networkConfig) return encode(readConfig(stored));
      if (failing) {
        failing = false;
        throw new Error('read failed');
      }
      return encode([1, id, 0, 0]);
    },
    async writeCharacteristicWithResponseForService(_service, _characteristic, value) {
      const chunk = Buffer.from(value, 'base64');
      id = chunk[1];
      stored = failing = !!(chunk[2] & 0x80);
    },
  };
  let state;
  watchNetwork(device, controller.signal, (job) => job(), () => false, (update) => {
    state = typeof update === 'function' ? update(state) : update;
    ready.resolve();
  });
  await ready.promise;
  const message = await state.save(packet);
  return { message, state };
}

const off = [1, 0, 0, 0, 0, 0, 0];
const home = [1, 1, 0, 0, ...Buffer.from('Home\0\0\0')];

test('an unconfirmed save shows what the machine stored', async (t) => {
  const packet = networkPayload({ mode: 'wifi', ssid: 'Home', wifiPassword: 'x'.repeat(8) });
  const { message, state } = await saveUnconfirmed(t, packet, (stored) => stored ? home : off);
  assert.match(message, /not confirmed/);
  assert.deepEqual([state.config.ssid, state.config.wifiPassword, state.configFailed, state.link], ['Home', true, false, null]);
});

test('an unconfirmed forget shows that the settings are gone', async (t) => {
  const { message, state } = await saveUnconfirmed(t, networkPayload(null), (stored) => stored ? off : home);
  assert.match(message, /not confirmed/);
  assert.deepEqual([state.config.ssid, state.configFailed], ['', false]);
});

test('an unconfirmed save leaves the settings unknown if they cannot be read either', async (t) => {
  const { message, state } = await saveUnconfirmed(t, networkPayload(null), (stored) => {
    if (stored) throw new Error('read failed');
    return home;
  });
  assert.match(message, /not confirmed/);
  assert.deepEqual([state.config, state.configFailed], [undefined, true]);
});

test('disconnect during the first settings packet stops the save and queued reload', async (t) => {
  const controller = new AbortController();
  const { signal } = controller;
  t.after(() => controller.abort());
  const ready = Promise.withResolvers();
  const writing = Promise.withResolvers();
  const finishWrite = Promise.withResolvers();
  const writes = [];
  const reads = [];
  const device = {
    async readCharacteristicForService(_service, characteristic) {
      reads.push(characteristic);
      return { value: Buffer.from(characteristic === networkConfig
        ? [1, 0, 0, 0, 0, 0, 0] : [1, 7, 0, 0]).toString('base64') };
    },
    async writeCharacteristicWithResponseForService(_service, characteristic, packet) {
      assert.equal(characteristic, network);
      writes.push([...Buffer.from(packet, 'base64')]);
      writing.resolve();
      await finishWrite.promise;
    },
  };
  let tail = Promise.resolve();
  let pending = 0;
  const enqueue = (job) => {
    pending++;
    const run = tail.then(() => { signal.throwIfAborted(); return job(); }).finally(() => pending--);
    tail = run.catch(() => {});
    return run;
  };
  let publications = 0;
  let state;
  watchNetwork(device, signal, enqueue, () => pending > 0, (update) => {
    publications++;
    state = typeof update === 'function' ? update(state) : update;
    ready.resolve();
  });
  await ready.promise;
  const payload = Uint8Array.from({ length: 18 }, (_, i) => i + 11);
  const saving = state.save(payload);
  await writing.promise;
  const reloading = state.reload();
  assert.equal(pending, 2);
  assert.deepEqual(reads, [networkConfig, network, network]);
  controller.abort();
  finishWrite.resolve();

  assert.match(await saving, /Save not confirmed/);
  await assert.rejects(reloading, { name: 'AbortError' });
  assert.deepEqual(writes, [[1, 8, 0, ...payload.subarray(0, 17)]]);
  assert.deepEqual(reads, [networkConfig, network, network]);
  assert.equal(publications, 1);
});
