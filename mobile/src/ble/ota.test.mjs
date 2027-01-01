import assert from 'node:assert/strict';
import test from 'node:test';
import { transferProgress, updateRequest, uploadFirmware } from '@/ble/ota';

const service = '6e400001-b5a3-f393-e0a9-e50e24dcca9e';
const control = '6e400008-b5a3-f393-e0a9-e50e24dcca9e';
const data = '6e400009-b5a3-f393-e0a9-e50e24dcca9e';
const image = Uint8Array.from({ length: 12_000 }, (_, i) => i % 251);
const signature = Uint8Array.from({ length: 64 }, (_, i) => 100 + i);

function status(phase, result = 0, received = 0, size = image.length) {
  const bytes = Buffer.alloc(12);
  bytes.set([1, phase, result]);
  bytes.writeUInt32LE(received, 4);
  bytes.writeUInt32LE(size, 8);
  return { value: bytes.toString('base64') };
}

function machine(...statuses) {
  const commands = [];
  const packets = [];
  const reads = [];
  const progress = [];
  const controller = new AbortController();
  const device = {
    mtu: 517,
    async writeCharacteristicWithResponseForService(id, uuid, value) {
      assert.deepEqual([id, uuid], [service, control]);
      commands.push([...Buffer.from(value, 'base64')]);
    },
    async readCharacteristicForService(id, uuid) {
      assert.deepEqual([id, uuid], [service, control]);
      assert.ok(statuses.length, 'unexpected read');
      reads.push(packets.length);
      return statuses.shift();
    },
    async writeCharacteristicWithoutResponseForService(id, uuid, value) {
      assert.deepEqual([id, uuid], [service, data]);
      const bytes = Buffer.from(value, 'base64');
      const offset = bytes.readUInt32LE();
      const length = bytes.length - 4;
      assert.deepEqual([...bytes.subarray(4)], [...image.subarray(offset, offset + length)]);
      packets.push([offset, length]);
    },
  };
  const run = () =>
    uploadFirmware(device, image, (p) => progress.push(p), controller.signal, signature);
  return { device, commands, packets, reads, progress, controller, run };
}

test('estimates remaining time from confirmed bytes after an initial speed sample', () => {
  assert.equal(transferProgress(100, 500, 1499).seconds, undefined);
  assert.equal(transferProgress(100, 500, 1500).seconds, 6);
  assert.equal(transferProgress(300, 500, 5000).seconds, 4);
  assert.equal(transferProgress(499, 500, 6000).seconds, 1);
});

test('waits for receiving, caps payloads, retries from the board offset and verifies install', async () => {
  const m = machine(
    status(1),
    status(2),
    status(2, 0, 3556),
    status(2, 0, 11_684),
    status(3, 10, 12_000),
  );
  await m.run();
  assert.deepEqual(m.commands, [[3, 0xE0, 0x2E, 0, 0, ...signature]]);
  assert.deepEqual(m.reads, [0, 0, 16, 32, 33]);
  assert.deepEqual(m.packets, [
    ...Array.from({ length: 16 }, (_, i) => [508 * i, 508]),
    ...Array.from({ length: 16 }, (_, i) => [3556 + 508 * i, 508]),
    [11_684, 316],
  ]);
  assert.deepEqual(
    m.progress.map((p) => p.fraction ?? p.phase),
    [3556 / 12_000, 11_684 / 12_000, 'installed'],
  );
});

test('uses negotiated MTU and never treats a complete write as installation', async () => {
  const m = machine(status(2), status(2, 0, 8188), status(3, 0, 12_000));
  m.device.mtu = 185;
  await assert.rejects(m.run(), /not confirmed/);
  assert.deepEqual(m.reads, [0, 46, 68]);
  assert.deepEqual(m.packets, [
    ...Array.from({ length: 67 }, (_, i) => [178 * i, 178]),
    [11_926, 74],
  ]);
  assert.deepEqual(
    m.progress.map((p) => p.fraction),
    [8188 / 12_000],
  );
  assert.deepEqual(m.commands.at(-1), [2]);
});

test('rejects board failures, malformed status and unrelated sessions before sending data', async () => {
  for (const [reply, reason] of [
    [status(0, 1, 0, 0), /not ready/],
    [status(0, 8), /another machine/],
    [{ value: null }, /Invalid/],
    [status(2, 0, 0, 1000), /size/],
    [status(3, 10, image.length), /offset/],
  ]) {
    const m = machine(reply);
    await assert.rejects(m.run(), reason);
    assert.deepEqual(m.packets, []);
    assert.deepEqual(m.commands.at(-1), [2]);
  }
});

test('bounds retries without acknowledged progress', async () => {
  const m = machine(...Array.from({ length: 10 }, () => status(2)));
  m.device.mtu = 23;
  await assert.rejects(m.run(), /stalled/);
  assert.deepEqual(m.reads, [0, 48, 96, 144, 192, 240, 288]);
  assert.deepEqual(m.packets[48], [0, 16]);
  assert.deepEqual(m.packets[47], [752, 16]);
  assert.deepEqual(m.commands.at(-1), [2]);
  assert.deepEqual(m.progress, []);
});

test('cancellation skips entry or interrupts a hung write and preserves the failure', async () => {
  const before = machine();
  before.controller.abort();
  await assert.rejects(before.run(), /cancelled/);
  assert.deepEqual(before.commands, []);

  const m = machine(status(2));
  m.device.writeCharacteristicWithoutResponseForService = () => {
    m.device.writeCharacteristicWithResponseForService = async () => {
      throw new Error('offline');
    };
    queueMicrotask(() => m.controller.abort());
    return new Promise(() => {});
  };
  await assert.rejects(m.run(), /cancelled/);
});

test('times out even if a native control write never returns', async (t) => {
  t.mock.timers.enable({ apis: ['setTimeout'] });
  const m = machine();
  const write = m.device.writeCharacteristicWithResponseForService;
  m.device.writeCharacteristicWithResponseForService = () => {
    m.device.writeCharacteristicWithResponseForService = write;
    return new Promise(() => {});
  };
  const upload = m.run();
  t.mock.timers.tick(10_000);
  await assert.rejects(upload, /timed out/);
  assert.deepEqual(m.commands, [[2]]);
});

test('an update cannot start without a complete signature', async () => {
  assert.throws(() => updateRequest(image.length), /signature/);
  const m = machine();
  await assert.rejects(uploadFirmware(m.device, image, () => {}, m.controller.signal, signature.slice(1)), /signature/);
  assert.deepEqual(m.commands, []);
});

test('result code 11 reports a rejected signature', async () => {
  const m = machine(status(0, 11));
  await assert.rejects(
    m.run(),
    /signature/i,
  );
});
