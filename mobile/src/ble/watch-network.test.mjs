import assert from 'node:assert/strict';
import test from 'node:test';
import { network, networkConfig } from '@/ble/protocol';
import { watchNetwork } from '@/ble/watch-network';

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
