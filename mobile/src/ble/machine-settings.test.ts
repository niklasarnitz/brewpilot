import { readFileSync } from 'node:fs';
import { expect, test } from 'vitest';
import {
  decodeCounters, decodeDiagnosticTotal, decodeEvent, decodeFoundScales, decodeHealth, decodeScaleActivity, decodeScaleAssignments, decodeSettings,
  type DiagnosticEvent, formatScaleAddress, machineCommands, MachineInputError, parseTarget, readDiagnosticTotals, readEvents,
  sameScale, selectScaleObservation,
} from '@/ble/machine-settings';
import { eventTitle, faultTitle } from '@/lib/diagnostic-events';
import {
  commandSession, createCommandRouter, MachineCommandRejected, UncertainMachineWrite,
} from '@/lib/machine-commands';
import { assert } from '@/test/assert';

const hex = (value: string) => Buffer.from(value.replaceAll(' ', ''), 'hex');
const text = (value: string) => [Buffer.byteLength(value), ...Buffer.from(value)];
const withScale = hex('78563412 0200 67452301 00000000 90010000 ffffffff 02c3a9 00 0178 00 00 10270000 00000000 ff000000 64000000 b0040000 01 563412efcdab 0102');
// Per dose: amount, tenths, flow. 2500 pulses poured 42.0 g at 16 mg per pulse; the third is maximal.
const weighed = hex('c4090000 a401 803e0000 00000000 0000 00000000 ffffffff ffff ffffffff 00000000 0000 00000000');
const settings = Buffer.concat([withScale, weighed]);

test('the firmware activity stream keeps each group’s phase and signed weight', () => {
  const fixture = new URL('../../../tests/scale-activity.hex', import.meta.url);
  const golden = hex(JSON.parse(readFileSync(fixture, 'utf8')) as string);
  const activity = decodeScaleActivity(golden);
  assert.deepStrictEqual(activity, {
    programState: 'saved', programOwner: 0xF2345678,
    groups: [{ link: 3, phase: 'taring', grams: -2.3 }, { link: 3, phase: 'settling', grams: 1_690_906 },],
  });
  const withheld = Uint8Array.from(golden);
  new DataView(withheld.buffer).setInt32(4, -0x80000000, true);
  assert.strictEqual(decodeScaleActivity(withheld).groups[0].grams, null);
  assert.strictEqual(golden.length, 18);
  assert.throws(() => decodeScaleActivity(golden.subarray(0, -1)));
  assert.throws(() => decodeScaleActivity(Uint8Array.of(...golden, 0)));
  assert.throws(() => decodeScaleActivity(golden.with(0, 2)));
  assert.throws(() => decodeScaleActivity(golden.with(1, 6)));
});

test('text that is not valid UTF-8 is rejected like any other malformed field', () => {
  const lunar = Uint8Array.of(1, 1, 2, 3, 4, 5, 6, 0, 1, 5, ...Buffer.from('Lunar'));
  assert.strictEqual(decodeFoundScales(lunar)[0].name, 'Lunar');
  const hostile = Uint8Array.of(1, 1, 2, 3, 4, 5, 6, 0, 1, 1, 0xFF);
  assert.throws(() => decodeFoundScales(hostile), /Invalid machine data/);
});

test('the scale of a session is the one that weighs, else a connected one', () => {
  const taring = { link: 3, phase: 'taring', grams: -3.2 } as const;
  const settling = { link: 3, phase: 'settling', grams: 202.9 } as const;
  const idle = { link: 3, phase: 'idle', grams: 203.1 } as const;
  assert.deepStrictEqual(selectScaleObservation({ groups: [taring, settling] }), taring);
  assert.deepStrictEqual(selectScaleObservation({ groups: [settling, taring] }), taring);
  assert.deepStrictEqual(selectScaleObservation({ groups: [idle, settling] }), settling);
  assert.deepStrictEqual(selectScaleObservation({ groups: [{ ...idle, link: 4 }, idle] }), idle);
});

test('workflow commands distinguish cancel from screen exit and encode the entire weight', async () => {
  const calls: number[][] = [];
  const api = machineCommands(async (operation, bytes) => {
    calls.push([operation, ...bytes]);
    return new Uint8Array();
  });
  await api.teach('arm', 711, 0xF2345678);
  await api.teach('cancel');
  await api.teach('disarm', 0, 0xF2345678);
  await api.teach('open');
  await api.teach('close');
  assert.deepStrictEqual(calls, [
    [19, 2, 199, 2, 0x78, 0x56, 0x34, 0xF2], [19, 0, 0, 0, 0, 0, 0, 0], [19, 3, 0, 0, 0x78, 0x56, 0x34, 0xF2],
    [19, 1, 0, 0, 0, 0, 0, 0], [19, 4, 0, 0, 0, 0, 0, 0],
  ]);
  assert.strictEqual('calibrate' in api, false);
});

test('settings decode named timed targets and one scale without losing zero or maximum targets', () => {
  assert.deepStrictEqual(decodeSettings(settings), {
    revision: 0x12345678, mode: 2, doseState: 'loaded',
    targets: [0x01234567, 0, 400, 0xFFFFFFFF], names: ['é', '', 'x', ''],
    cleaningState: 'ready', cleaning: { pumpMs: 10_000, pauseMs: 0, cycles: 255, reminderEvery: 100 }, teaMs: 1200,
    scale: { address: [0x56, 0x34, 0x12, 0xEF, 0xCD, 0xAB], addressType: 1, driver: 2 },
    weighed: [
      { amount: 2500, tenths: 420, flow: 16_000 }, { amount: 0, tenths: 0, flow: 0 },
      { amount: 0xFFFFFFFF, tenths: 0xFFFF, flow: 0xFFFFFFFF }, { amount: 0, tenths: 0, flow: 0 },
    ],
  });
  const noScale = Buffer.concat([withScale.subarray(0, -8).with(withScale.length - 9, 0), weighed]);
  assert.deepStrictEqual(decodeSettings(noScale).weighed, decodeSettings(settings).weighed);
  assert.strictEqual(decodeSettings(noScale).scale, undefined);
  assert.strictEqual(decodeSettings(noScale.with(5, 2)).doseState, 'unavailable');
  assert.strictEqual(decodeSettings(noScale.with(29, 2)).cleaningState, 'unavailable');
  assert.throws(() => decodeSettings(settings.with(29, 3)));
  assert.throws(() => decodeSettings(settings.subarray(0, -1)));
  assert.throws(() => decodeSettings(withScale));
  assert.throws(() => decodeSettings(noScale.subarray(0, -1)));
  assert.throws(() => decodeSettings(settings.with(5, 3)));
  assert.throws(() => decodeSettings(settings.with(24, 0xFF)));
  assert.throws(() => decodeSettings(Uint8Array.of(...settings, 0)));
});

test('cleaning encodes a masked edit and a separate confirmed replacement', async () => {
  const golden = hex(JSON.parse(readFileSync(new URL('../../../tests/cleaning-edit.hex', import.meta.url), 'utf8')) as string);
  const frames: Buffer[] = [];
  const request = commandSession(hex('0200 78563412 00000000 00'), async (frame) => {
    frames.push(Buffer.from(frame));
    return Uint8Array.of(...frame.slice(0, 10), 0);
  });
  const commands = machineCommands(request);
  await commands.setCleaning({ cycles: 10 });
  assert.deepStrictEqual(frames, [golden]);
  assert.throws(() => void commands.setCleaning({}), MachineInputError);
  assert.throws(() => void commands.setCleaning({ cycles: 11 }), MachineInputError);
  assert.throws(() => void commands.setCleaning({ pumpMs: 20_001 }), MachineInputError);
  assert.throws(() => void commands.setCleaning({ pauseMs: 20_001 }), MachineInputError);
});

test('scale assignment reads preserve group order and reject malformed identities or flags', () => {
  const primary = { address: [0x56, 0x34, 0x12, 0xEF, 0xCD, 0xAB], addressType: 1, driver: 2 };
  const secondary = { address: [7, 8, 9, 10, 11, 12], addressType: 3, driver: 0 };
  const reply = hex('01 563412efcdab0102 01 0708090a0b0c0300');
  assert.deepStrictEqual(decodeScaleAssignments(reply), { primary, secondary });
  assert.deepStrictEqual(decodeScaleAssignments(hex('01 563412efcdab0102 00')), { primary, secondary: undefined });
  assert.deepStrictEqual(decodeScaleAssignments(hex('0000')), { primary: undefined, secondary: undefined });
  for (const invalid of [reply.with(9, 2), reply.with(16, 4), reply.with(17, 3), reply.subarray(0, -1),
    Uint8Array.of(...reply, 0), hex('00 01 0708090a0b0c0300'), hex('01 0000000000000102 00')]) {
    assert.throws(() => decodeScaleAssignments(invalid));
  }
});

test('a found scale can be paired with the identity the machine reported', async () => {
  const calls: [number, Buffer][] = [];
  const commands = machineCommands(async (op, payload) => {
    calls.push([op, Buffer.from(payload)]);
    return op === 22 ? Uint8Array.of(2, ...hex('563412efcdab0101'), ...text('BOOKOO_SC 1'), ...hex('563412efcdab0002'), ...text('')) : new Uint8Array();
  });
  const [bookoo, unnamed] = await commands.searchScales();
  assert.deepStrictEqual(bookoo, { address: [0x56, 0x34, 0x12, 0xEF, 0xCD, 0xAB], addressType: 1, driver: 1, name: 'BOOKOO_SC 1' });
  await commands.setScale(bookoo);
  await commands.removeScales();
  assert.deepStrictEqual(calls, [[22, hex('')], [11, hex('563412efcdab0101')], [11, hex('')]]);
  assert.strictEqual(sameScale(bookoo, { ...bookoo, driver: 0 }), true);
  assert.strictEqual(sameScale(bookoo, unnamed), false);
  assert.strictEqual(sameScale(bookoo, { ...bookoo, address: [1, ...bookoo.address.slice(1)] }), false);
  assert.strictEqual(sameScale(bookoo, undefined), false);
});

test('scale assignment writes send only the groups being edited unless replacing the pair', async () => {
  const calls: [number, Buffer][] = [];
  const assignments = hex('01 563412efcdab0102 01 0708090a0b0c0300');
  const commands = machineCommands(async (op, payload) => {
    calls.push([op, Buffer.from(payload)]);
    return op === 16 ? assignments : new Uint8Array();
  });
  const { primary, secondary } = await commands.scaleAssignments();
  assert.isDefined(primary);
  assert.isDefined(secondary);
  const updated = { ...primary, driver: 1 };
  await commands.setScale(updated);
  await commands.setScale(updated, secondary);
  await commands.setScale(updated, null);
  await commands.setSecondaryScale(secondary);
  await commands.setSecondaryScale(null);
  assert.throws(() => void commands.setScale(updated, { ...secondary, address: [0, 0, 0, 0, 0, 0] }), MachineInputError);
  assert.deepStrictEqual(calls, [
    [16, hex('')], [11, hex('563412efcdab0101')], [11, hex('563412efcdab0101 01 0708090a0b0c0300')],
    [11, hex('563412efcdab0101 00')], [21, hex('01 0708090a0b0c0300')], [21, hex('00')],
  ]);
});

test('health respects signed sensor values, omitted probes and unsigned 64-bit flow sample times', () => {
  const health = Uint8Array.of(
    ...text('v1.2.3'), ...text('0.3'), ...text('rancilio-s27'),
    ...hex('0b000000 0d000000 00020100 00010200 04000000 67000000 98000000 b6ff'),
    ...hex('01 03000000 05000000 08000000 01 feffffff 63ffffff'),
    ...hex('0100000000002000 1e000000 3c000000 0200000000000000 05000000 06000000'),
  );
  assert.deepStrictEqual(decodeHealth(health), {
    firmware: 'v1.2.3', board: '0.3', model: 'rancilio-s27', uptimeSeconds: 11, boot: 13,
    freeHeap: 66_048, minimumHeap: 131_328, resetReason: 4, loopUs: 103, maxLoopUs: 152, rssi: -74,
    storage: { used: 3, free: 5, total: 8 }, probe: { status: -2, raw: -157 },
    flow: [{ sampleMs: 9_007_199_254_740_993n, pulses: 30, lastEdgeMs: 60 }, { sampleMs: 2n, pulses: 5, lastEdgeMs: 6 }],
  });
  assert.strictEqual(decodeHealth(health.with(-41, 0)).probe, undefined);
  assert.throws(() => decodeHealth(health.subarray(0, -1)));
});

test('counters preserve physical group order, full unsigned precision and cleaning flags', () => {
  const bytes = Buffer.alloc(218);
  const numbers = Array.from({ length: 27 }, (_, i) => 0x20000000000001n + BigInt(i));
  for (const [i, value] of numbers.entries()) bytes.writeBigUInt64LE(value, 1 + 8 * i);
  bytes[217] = 6;
  assert.deepStrictEqual(decodeCounters(bytes), {
    reliable: false, groups: [numbers.slice(0, 10), numbers.slice(10, 20)], machine: numbers.slice(20, 25),
    sinceCleaning: numbers.slice(25), reminders: [false, true], concurrent: true,
  });
  assert.throws(() => decodeCounters(bytes.with(217, 8)));
});

test('journal reads only present slots and decodes aggregate and signed measurement independently', async () => {
  const event = Uint8Array.of(...hex('02 04000000 1e000000 00000000 f1ffffff 0d020401'), ...text('v1.2.3'));
  assert.deepStrictEqual(decodeEvent(event, 1), {
    count: 2, event: { at: { boot: 4, uptimeSeconds: 30, unixSeconds: 0 }, measurement: -15,
      code: 13, context: 2, source: 4, severity: 1, firmware: 'v1.2.3' },
  });
  assert.deepStrictEqual(decodeEvent(Uint8Array.of(2), 2), { count: 2, event: undefined });
  assert.throws(() => decodeEvent(event, 2));
  assert.throws(() => decodeEvent(Uint8Array.of(21), 20));
  assert.deepStrictEqual(decodeDiagnosticTotal(hex('03000000 02000000 01000000 03000000 00000000 04000000 1e000000 78563412')), {
    count: 3, active: 2, first: { boot: 1, uptimeSeconds: 3, unixSeconds: 0 }, last: { boot: 4, uptimeSeconds: 30, unixSeconds: 0x12345678 },
  });
  const seen: number[][] = [];
  const commands = machineCommands(async (op, payload) => {
    seen.push([op, ...payload]);
    return event;
  });
  assert.strictEqual((await readEvents(commands)).length, 2);
  assert.deepStrictEqual(seen, [[4, 0, 0], [4, 0, 1]]);
});

test('the machine name is read with its length', async () => {
  const commands = (reply: Uint8Array) => machineCommands(async (op) => { assert.strictEqual(op, 23); return reply; });
  assert.strictEqual(await commands(hex('05436166c3a9')).machineName(), 'Café');
  await expect(commands(hex('05436166')).machineName()).rejects.toThrow();
  await expect(commands(Uint8Array.of(33, ...Array.from({ length: 33 }, () => 65))).machineName()).rejects.toThrow();
});

test('writes include revision, exact confirmation bytes and independent reset scopes', async () => {
  const calls: [number, Buffer][] = [];
  const commands = machineCommands(async (op, payload) => { calls.push([op, Buffer.from(payload)]); return new Uint8Array(); });
  await commands.setMode(0x12345678, 2);
  await commands.setTargets(0x78563412, [65_536, 0, 3000, 0xFFFFFFFF]);
  await commands.setName(3, 'é');
  await commands.setName(1, ' '.repeat(3));
  await commands.setCleaning({ pumpMs: 10_000, pauseMs: 0, cycles: 10, reminderEvery: 0 });
  const address = [0x56, 0x34, 0x12, 0xEF, 0xCD, 0xAB];
  assert.strictEqual(formatScaleAddress(address), 'AB:CD:EF:12:34:56');
  await commands.setScale({ address, addressType: 1, driver: 2 });
  await commands.reset({ scope: 'groupCounter', group: 2, counter: 8 });
  await commands.reset({ scope: 'machineCounter', counter: 4 });
  await commands.reset({ scope: 'group', group: 2 });
  await commands.reset({ scope: 'cleaning', group: 1 });
  await commands.reset({ scope: 'usage' });
  await commands.clearDiagnostics();
  await commands.setTea(984);
  await commands.setMachineName('Café');
  await commands.setMachineName('  ');
  assert.deepStrictEqual(calls, [
    [7, hex('785634120201')], [8, hex('12345678 00000100 00000000 b80b0000 ffffffff')], [9, hex('03c3a9')], [9, hex('01')],
    [10, hex('0f 10270000 00000000 0a000000 00000000')], [11, hex('563412efcdab0102')],
    [12, hex('00020801')], [12, hex('01000401')], [12, hex('02020001')], [12, hex('03010001')], [12, hex('04000001')],
    [13, hex('01')], [15, hex('d8030000')], [24, hex('436166c3a9')], [24, hex('')],
  ]);
  assert.throws(() => void commands.setName(0, '☕'.repeat(11)), MachineInputError);
  assert.throws(() => void commands.setName(0, 'a\nb'), MachineInputError);
  assert.throws(() => void commands.setMachineName('ü'.repeat(16) + 'a'), MachineInputError);
  assert.throws(() => void commands.setTea(0), MachineInputError);
  assert.throws(() => void commands.reset({ scope: 'cleaning', group: 0 }), MachineInputError);
  assert.strictEqual(calls.length, 15);
  assert.strictEqual(parseTarget('25,3', 1), 253);
  assert.strictEqual(parseTarget('100.1', 1), undefined);
  assert.strictEqual(parseTarget('', 2), 0);
  assert.strictEqual(parseTarget('4294967296', 0), undefined);
  assert.strictEqual(parseTarget('27.5', 0), undefined);
  assert.strictEqual(parseTarget('27,34', 2), 27_340);
  assert.strictEqual(parseTarget('0', 2), undefined);
  assert.strictEqual(parseTarget('4294967.295', 2), 0xFFFFFFFF);
  assert.strictEqual(parseTarget('4294967.296', 2), undefined);
});

test('settings read back the current revision after rejection and the applied value after a lost reply', async () => {
  const router = createCommandRouter('A0123456789B');
  const commands = machineCommands(router.request.bind(router));
  const sent: (number | string)[][] = [];
  let current: Uint8Array = settings;
  router.attach(router.machineId, {
    failed: () => {},
    request: async (operation, payload) => {
      if (operation === 1) return current;
      sent.push(['old', operation, ...payload]);
      if (sent.length === 1) {
        current = current.with(0, 0x79);
        throw new MachineCommandRejected(4);
      }
      current = Buffer.from(current.with(0, 0x7A).with(4, 0)).fill(0, 6, 22);
      throw new Error('Reply lost after applying the change');
    },
  });

  const before = await commands.settings();
  await expect(commands.setMode(before.revision, 0)).rejects.toMatchObject({ name: 'MachineCommandRejected', result: 4 });
  const fresh = await commands.settings();
  assert.strictEqual(fresh.revision, 0x12345679);
  assert.strictEqual(fresh.mode, 2);

  await expect(commands.setMode(fresh.revision, 0)).rejects.toThrow(UncertainMachineWrite);
  router.attach(router.machineId, {
    failed: () => {},
    request: async (operation, payload) => {
      sent.push(['new', operation, ...payload]);
      return current;
    },
  });
  const recovered = await commands.settings();
  assert.strictEqual(recovered.revision, 0x1234567A);
  assert.strictEqual(recovered.mode, 0);
  assert.deepStrictEqual(recovered.targets, [0, 0, 0, 0]);
  assert.deepStrictEqual(sent, [
    ['old', 7, 0x78, 0x56, 0x34, 0x12, 0, 1],
    ['old', 7, 0x79, 0x56, 0x34, 0x12, 0, 1],
    ['new', 1],
  ]);
});

test('a payload-free duplicate leaves a write uncertain and keeps its session for read-back', async () => {
  const router = createCommandRouter('A0123456789B');
  const commands = machineCommands(router.request.bind(router));
  const frames: Buffer[] = [];
  const request = commandSession(hex('0200 78563412 00000000 00'), async (frame) => {
    frames.push(Buffer.from(frame));
    return frame[1] === 7 ? Uint8Array.of(...frame.slice(0, 10), 5)
      : Uint8Array.of(...frame.slice(0, 10), 0, ...settings.with(0, 0x79));
  });
  router.attach(router.machineId, { request, failed: () => assert.fail('the link was dropped') });

  await expect(commands.setMode(0x12345678, 0)).rejects.toThrow(UncertainMachineWrite);
  const current = await commands.settings();
  assert.strictEqual(current.revision, 0x12345679);
  assert.strictEqual(current.mode, 2);
  assert.deepStrictEqual(frames, [hex('0207 78563412 01000000 78563412 0001'), hex('0201 78563412 02000000')]);
});

test('diagnostic totals keep later codes after a failed read and a latch with no occurrences', async () => {
  const seen: number[][] = [];
  const commands = machineCommands(async (op, payload) => {
    seen.push([op, ...payload]);
    if (payload[1] === 2) throw new Error('Unavailable');
    const bytes = Buffer.alloc(32);
    bytes.writeUInt32LE(payload[1] ? 3 : 0);
    bytes.writeUInt32LE(payload[1] ? 0 : 64, 4);
    return bytes;
  });
  const totals = await readDiagnosticTotals(commands);
  assert.deepStrictEqual(seen, Array.from({ length: 18 }, (_, code) => [4, 1, code]));
  assert.strictEqual(totals[0]?.count, 0);
  assert.strictEqual(totals[0]?.active, 64);
  assert.strictEqual(totals[2], undefined);
  assert.strictEqual(totals[16]?.count, 3);
  assert.strictEqual(totals[17]?.count, 3);
});

// Only the fields a title reads are given; the others are placeholders.
const diagnosticEvent = (part: Pick<DiagnosticEvent, 'code' | 'context' | 'source'>): DiagnosticEvent =>
  ({ at: { boot: 0, uptimeSeconds: 0, unixSeconds: 0 }, measurement: 0, severity: 0, firmware: '', ...part });

test('new settings faults and scale events retain their firmware IDs in diagnostic labels', () => {
  assert.strictEqual(faultTitle(0, 0x0C00), 'Unreadable settings: Shot history namespace, LAN identity');
  assert.strictEqual(eventTitle(diagnosticEvent({ code: 0, context: 10, source: 0 }), true), 'Unreadable settings: Shot history namespace');
  assert.strictEqual(eventTitle(diagnosticEvent({ code: 1, context: 11, source: 0 }), true), 'Settings save failed: LAN identity');
  assert.strictEqual(eventTitle(diagnosticEvent({ code: 16, context: 2, source: 4 }), true), 'Group 2: Scale readings lost');
  assert.strictEqual(eventTitle(diagnosticEvent({ code: 17, context: 1, source: 4 }), true), 'Group 1: Cup removed from scale');
  assert.strictEqual(eventTitle(diagnosticEvent({ code: 18, context: 0, source: 1 }), true), 'Wi-Fi update failed');
});

test('a machine with one group does not name it', () => {
  assert.strictEqual(eventTitle(diagnosticEvent({ code: 17, context: 1, source: 4 }), false), 'Cup removed from scale');
});

test('an event code the app does not know is shown by its number', () => {
  assert.strictEqual(eventTitle(diagnosticEvent({ code: 255, context: 0, source: 0 }), true), 'Machine event 255');
});
