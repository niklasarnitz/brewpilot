import assert from 'node:assert/strict';
import test from 'node:test';
import {
  machineCommands as commandRouter, MachineCommandRejected, UncertainMachineWrite,
} from '../lib/machine-commands.ts';
import {
  decodeSettings, decodeHealth, decodeCounters, decodeEvent, decodeDiagnosticTotal,
  machineCommands, parseScaleAddress, formatScaleAddress, parseTarget, readEvents,
} from './machine-settings.ts';

const hex = (value) => Buffer.from(value.replaceAll(' ', ''), 'hex');
const text = (value) => [Buffer.byteLength(value), ...Buffer.from(value)];
const settings = hex('78563412 0200 67452301 00000000 90010000 ffffffff 02c3a9 00 0178 00 10270000 00000000 ff000000 64000000 b0040000 01 563412efcdab 0102');

test('settings decode named timed targets and one scale without losing zero or maximum targets', () => {
  assert.deepEqual(decodeSettings(settings), {
    revision: 0x12345678, mode: 2, doseFault: false,
    targets: [0x01234567, 0, 400, 0xffffffff], names: ['é', '', 'x', ''],
    cleaning: { pumpMs: 10000, pauseMs: 0, cycles: 255, reminderEvery: 100 }, teaMs: 1200,
    scale: { address: [0x56, 0x34, 0x12, 0xef, 0xcd, 0xab], addressType: 1, driver: 2 },
  });
  const noScale = settings.subarray(0, -8).with(settings.length - 9, 0);
  assert.equal(decodeSettings(noScale).scale, undefined);
  assert.equal(decodeSettings(noScale.with(5, 1)).doseFault, true);
  assert.throws(() => decodeSettings(settings.subarray(0, -1)));
  assert.throws(() => decodeSettings(settings.with(5, 2)));
  assert.throws(() => decodeSettings(settings.with(24, 0xff)));
  assert.throws(() => decodeSettings(Uint8Array.of(...settings, 0)));
});

test('health respects signed sensor values, omitted probes and unsigned 64-bit flow sample times', () => {
  const health = Uint8Array.of(
    ...text('v1.2.3'), ...text('0.3'), ...text('rancilio-s27'),
    ...hex('0b000000 0d000000 00020100 00010200 04000000 67000000 98000000 b6ff'),
    ...hex('01 03000000 05000000 08000000 01 feffffff 63ffffff'),
    ...hex('0100000000002000 1e000000 3c000000 0200000000000000 05000000 06000000'),
  );
  assert.deepEqual(decodeHealth(health), {
    firmware: 'v1.2.3', board: '0.3', model: 'rancilio-s27', uptimeSeconds: 11, boot: 13,
    freeHeap: 66048, minimumHeap: 131328, resetReason: 4, loopUs: 103, maxLoopUs: 152, rssi: -74,
    storage: { used: 3, free: 5, total: 8 }, probe: { status: -2, raw: -157 },
    flow: [{ sampleMs: 9007199254740993n, pulses: 30, lastEdgeMs: 60 }, { sampleMs: 2n, pulses: 5, lastEdgeMs: 6 }],
  });
  assert.equal(decodeHealth(health.with(health.length - 41, 0)).probe, undefined);
  assert.throws(() => decodeHealth(health.subarray(0, -1)));
});

test('counters preserve physical group order, full unsigned precision and cleaning flags', () => {
  const bytes = Buffer.alloc(218);
  const numbers = Array.from({ length: 27 }, (_, i) => 0x20000000000001n + BigInt(i));
  numbers.forEach((value, i) => bytes.writeBigUInt64LE(value, 1 + 8 * i));
  bytes[217] = 6;
  assert.deepEqual(decodeCounters(bytes), {
    reliable: false, groups: [numbers.slice(0, 10), numbers.slice(10, 20)], machine: numbers.slice(20, 25),
    sinceCleaning: numbers.slice(25), reminders: [false, true], concurrent: true,
  });
  assert.throws(() => decodeCounters(bytes.with(217, 8)));
});

test('journal reads only present slots and decodes aggregate and signed measurement independently', async () => {
  const event = Uint8Array.of(...hex('02 04000000 1e000000 00000000 f1ffffff 0d020401'), ...text('v1.2.3'));
  assert.deepEqual(decodeEvent(event, 1), {
    count: 2, event: { at: { boot: 4, uptimeSeconds: 30, unixSeconds: 0 }, measurement: -15,
      code: 13, context: 2, source: 4, severity: 1, firmware: 'v1.2.3' },
  });
  assert.deepEqual(decodeEvent(Uint8Array.of(2), 2), { count: 2, event: undefined });
  assert.throws(() => decodeEvent(event, 2));
  assert.throws(() => decodeEvent(Uint8Array.of(21), 20));
  assert.deepEqual(decodeDiagnosticTotal(hex('03000000 02000000 01000000 03000000 00000000 04000000 1e000000 78563412')), {
    count: 3, active: 2, first: { boot: 1, uptimeSeconds: 3, unixSeconds: 0 }, last: { boot: 4, uptimeSeconds: 30, unixSeconds: 0x12345678 },
  });
  const seen = [];
  const commands = machineCommands(async (op, payload) => {
    seen.push([op, ...payload]);
    return event;
  });
  assert.equal((await readEvents(commands)).length, 2);
  assert.deepEqual(seen, [[4, 0, 0], [4, 0, 1]]);
});

test('writes include revision, exact confirmation bytes and independent reset scopes', async () => {
  const calls = [];
  const commands = machineCommands(async (op, payload) => { calls.push([op, Buffer.from(payload)]); return new Uint8Array(); });
  await commands.setMode(0x12345678, 2);
  await commands.setTargets(0x78563412, [65536, 0, 3000, 0xffffffff]);
  await commands.setName(3, 'é');
  await commands.setCleaning({ pumpMs: 10000, pauseMs: 0, cycles: 255, reminderEvery: 0 });
  const address = parseScaleAddress('ab:cd:ef:12:34:56');
  assert.equal(formatScaleAddress(address), 'AB:CD:EF:12:34:56');
  await commands.setScale({ address, addressType: 1, driver: 2 });
  await commands.reset({ scope: 'groupCounter', group: 2, counter: 8 });
  await commands.reset({ scope: 'machineCounter', counter: 4 });
  await commands.reset({ scope: 'group', group: 2 });
  await commands.reset({ scope: 'cleaning', group: 1 });
  await commands.reset({ scope: 'usage' });
  await commands.clearDiagnostics();
  await commands.repairDoses(0x12345678, 1, [255, 320, 0, 0], ['', 'é', 'x', '']);
  await commands.setTea(984);
  assert.deepEqual(calls, [
    [7, hex('785634120201')], [8, hex('12345678 00000100 00000000 b80b0000 ffffffff')], [9, hex('03c3a9')],
    [10, hex('10270000 00000000 ff000000 00000000')], [11, hex('563412efcdab0102')],
    [12, hex('00020801')], [12, hex('01000401')], [12, hex('02020001')], [12, hex('03010001')], [12, hex('04000001')],
    [13, hex('01')], [14, hex('78563412 0101 ff000000 40010000 00000000 00000000 00 02c3a9 0178 00')], [15, hex('d8030000')],
  ]);
  assert.throws(() => commands.setName(0, '☕'.repeat(11)));
  assert.throws(() => commands.setName(0, 'a\nb'));
  assert.throws(() => commands.setTea(0));
  assert.throws(() => commands.reset({ scope: 'cleaning', group: 0 }));
  assert.equal(calls.length, 13);
  assert.equal(parseScaleAddress('00:00:00:00:00:00'), undefined);
  assert.equal(parseTarget('25,3', 1), 253);
  assert.equal(parseTarget('100.1', 1), undefined);
  assert.equal(parseTarget('', 2), 0);
  assert.equal(parseTarget('4294967296', 2), undefined);
});

test('settings read back the current revision after rejection and the applied value after a lost reply', async () => {
  const router = commandRouter('A0123456789B');
  const commands = machineCommands(router.request);
  const sent = [];
  let current = settings;
  router.attach('lan', router.machineId, {
    failed: () => {},
    request: async (operation, payload) => {
      if (operation === 1) return current;
      sent.push(['lan', operation, ...payload]);
      if (sent.length === 1) {
        current = current.with(0, 0x79);
        throw new MachineCommandRejected(4);
      }
      current = Buffer.from(current.with(0, 0x7a).with(4, 0)).fill(0, 6, 22);
      throw new Error('Reply lost after applying the change');
    },
  });
  router.attach('ble', router.machineId, {
    failed: () => {},
    request: async (operation, payload) => {
      sent.push(['ble', operation, ...payload]);
      return current;
    },
  });

  const before = await commands.settings();
  await assert.rejects(commands.setMode(before.revision, 0), { name: 'MachineCommandRejected', result: 4 });
  const fresh = await commands.settings();
  assert.equal(fresh.revision, 0x12345679);
  assert.equal(fresh.mode, 2);

  await assert.rejects(commands.setMode(fresh.revision, 0), UncertainMachineWrite);
  const recovered = await commands.settings();
  assert.equal(recovered.revision, 0x1234567a);
  assert.equal(recovered.mode, 0);
  assert.deepEqual(recovered.targets, [0, 0, 0, 0]);
  assert.deepEqual(sent, [
    ['lan', 7, 0x78, 0x56, 0x34, 0x12, 0, 1],
    ['lan', 7, 0x79, 0x56, 0x34, 0x12, 0, 1],
    ['ble', 1],
  ]);
});
