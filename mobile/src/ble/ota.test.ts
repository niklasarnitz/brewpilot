import type { Characteristic, Device } from 'react-native-ble-plx';
import { afterEach, expect, test, vi } from 'vitest';
import { transferProgress, type UpdateProgress, updateRequest, uploadFirmware } from '@/ble/ota';
import { assert } from '@/test/assert';

afterEach(() => { vi.useRealTimers(); });

const characteristic = (part: Partial<Characteristic>) => part as Characteristic;
const service = '6e400001-b5a3-f393-e0a9-e50e24dcca9e';
const control = '6e400008-b5a3-f393-e0a9-e50e24dcca9e';
const data = '6e400009-b5a3-f393-e0a9-e50e24dcca9e';
const image = Uint8Array.from({ length: 12_000 }, (_, i) => i % 251);
const signature = Uint8Array.from({ length: 64 }, (_, i) => 100 + i);

function status(phase: number, result = 0, received = 0, size = image.length) {
  const bytes = Buffer.alloc(12);
  bytes.set([1, phase, result]);
  bytes.writeUInt32LE(received, 4);
  bytes.writeUInt32LE(size, 8);
  return characteristic({ value: bytes.toString('base64') });
}

function machine(...statuses: Characteristic[]) {
  const commands: number[][] = [];
  const packets: number[][] = [];
  const reads: number[] = [];
  const progress: UpdateProgress[] = [];
  const controller = new AbortController();
  const fake: Partial<Device> = {
    mtu: 517,
    async writeCharacteristicWithResponseForService(id, uuid, value) {
      assert.deepStrictEqual([id, uuid], [service, control]);
      commands.push([...Buffer.from(value, 'base64')]);
      return characteristic({});
    },
    async readCharacteristicForService(id, uuid) {
      assert.deepStrictEqual([id, uuid], [service, control]);
      assert.ok(statuses.length, 'unexpected read');
      reads.push(packets.length);
      const next = statuses.shift();
      assert.isDefined(next);
      return next;
    },
    async writeCharacteristicWithoutResponseForService(id, uuid, value) {
      assert.deepStrictEqual([id, uuid], [service, data]);
      const bytes = Buffer.from(value, 'base64');
      const offset = bytes.readUInt32LE();
      const length = bytes.length - 4;
      assert.deepStrictEqual([...bytes.subarray(4)], [...image.subarray(offset, offset + length)]);
      packets.push([offset, length]);
      return characteristic({});
    },
  };
  const device = fake as Device;
  const run = () =>
    uploadFirmware(device, image, (p) => progress.push(p), controller.signal, signature);
  return { device, commands, packets, reads, progress, controller, run };
}

test('estimates remaining time from confirmed bytes after an initial speed sample', () => {
  assert.strictEqual(transferProgress(100, 500, 1499).seconds, undefined);
  assert.strictEqual(transferProgress(100, 500, 1500).seconds, 6);
  assert.strictEqual(transferProgress(300, 500, 5000).seconds, 4);
  assert.strictEqual(transferProgress(499, 500, 6000).seconds, 1);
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
  assert.deepStrictEqual(m.commands, [[3, 0xE0, 0x2E, 0, 0, ...signature]]);
  assert.deepStrictEqual(m.reads, [0, 0, 16, 32, 33]);
  assert.deepStrictEqual(m.packets, [
    ...Array.from({ length: 16 }, (_, i) => [508 * i, 508]),
    ...Array.from({ length: 16 }, (_, i) => [3556 + 508 * i, 508]),
    [11_684, 316],
  ]);
  assert.deepStrictEqual(
    m.progress.map((p) => ('fraction' in p ? p.fraction : p.phase)),
    [3556 / 12_000, 11_684 / 12_000, 'installed'],
  );
});

test('uses negotiated MTU and never treats a complete write as installation', async () => {
  const m = machine(status(2), status(2, 0, 8188), status(3, 0, 12_000));
  m.device.mtu = 185;
  await expect(m.run()).rejects.toThrow(/not confirmed/);
  assert.deepStrictEqual(m.reads, [0, 46, 68]);
  assert.deepStrictEqual(m.packets, [
    ...Array.from({ length: 67 }, (_, i) => [178 * i, 178]),
    [11_926, 74],
  ]);
  assert.deepStrictEqual(
    m.progress.map((p) => ('fraction' in p ? p.fraction : undefined)),
    [8188 / 12_000],
  );
  assert.deepStrictEqual(m.commands.at(-1), [2]);
});

test('rejects board failures, malformed status and unrelated sessions before sending data', async () => {
  for (const [reply, reason] of [
    [status(0, 1, 0, 0), /not ready/],
    [status(0, 8), /another machine/],
    [characteristic({ value: null }), /Invalid/],
    [status(2, 0, 0, 1000), /size/],
    [status(3, 10, image.length), /offset/],
  ] as const) {
    const m = machine(reply);
    await expect(m.run()).rejects.toThrow(reason);
    assert.deepStrictEqual(m.packets, []);
    assert.deepStrictEqual(m.commands.at(-1), [2]);
  }
});

test('bounds retries without acknowledged progress', async () => {
  const m = machine(...Array.from({ length: 10 }, () => status(2)));
  m.device.mtu = 23;
  await expect(m.run()).rejects.toThrow(/stalled/);
  assert.deepStrictEqual(m.reads, [0, 48, 96, 144, 192, 240, 288]);
  assert.deepStrictEqual(m.packets[48], [0, 16]);
  assert.deepStrictEqual(m.packets[47], [752, 16]);
  assert.deepStrictEqual(m.commands.at(-1), [2]);
  assert.deepStrictEqual(m.progress, []);
});

test('cancellation skips entry or interrupts a hung write and preserves the failure', async () => {
  const before = machine();
  before.controller.abort();
  await expect(before.run()).rejects.toThrow(/cancelled/);
  assert.deepStrictEqual(before.commands, []);

  const m = machine(status(2));
  m.device.writeCharacteristicWithoutResponseForService = () => {
    m.device.writeCharacteristicWithResponseForService = async () => {
      throw new Error('offline');
    };
    queueMicrotask(() => m.controller.abort());
    return new Promise(() => {});
  };
  await expect(m.run()).rejects.toThrow(/cancelled/);
});

test('times out even if a native control write never returns', async () => {
  vi.useFakeTimers({ toFake: ['setTimeout', 'clearTimeout'] });
  const m = machine();
  const write = m.device.writeCharacteristicWithResponseForService.bind(m.device);
  m.device.writeCharacteristicWithResponseForService = () => {
    m.device.writeCharacteristicWithResponseForService = write;
    return new Promise(() => {});
  };
  const upload = m.run();
  vi.advanceTimersByTime(10_000);
  await expect(upload).rejects.toThrow(/timed out/);
  assert.deepStrictEqual(m.commands, [[2]]);
});

test('an update cannot start without a complete signature', async () => {
  assert.throws(() => updateRequest(image.length, new Uint8Array()), /signature/);
  const m = machine();
  await expect(uploadFirmware(m.device, image, () => {}, m.controller.signal, signature.slice(1))).rejects.toThrow(/signature/);
  assert.deepStrictEqual(m.commands, []);
});

test('result code 11 reports a rejected signature', async () => {
  const m = machine(status(0, 11));
  await expect(m.run()).rejects.toThrow(/signature/i);
});
