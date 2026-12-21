import test from 'node:test';
import assert from 'node:assert/strict';
import {
  commandSession, lanCommands, MachineCommandRejected, machineCommands, pendingBleReply, UncertainMachineWrite,
} from './machine-commands.ts';

const bytes = (...values) => Uint8Array.of(...values);
const token = [0x78, 0x56, 0x34, 0x92];
const hello = bytes(2, 0, ...token, 0, 0, 0, 0, 0);
const reply = (frame, result, ...payload) => bytes(...frame.slice(0, 10), result, ...payload);

test('command v2 emits little-endian envelopes and consumes an ID even on dispatcher rejection', async () => {
  let count = 0;
  const send = commandSession(hello, async (frame) => {
    count++;
    if (count === 1) {
      assert.deepEqual(frame, bytes(2, 9, ...token, 1, 0, 0, 0, 2, 0xc3, 0xa9));
      return reply(frame, 1);
    }
    assert.deepEqual(frame, bytes(2, 5, ...token, 2, 0, 0, 0, 17));
    return reply(frame, 0, 19, 0);
  });
  await assert.rejects(send(9, bytes(2, 0xc3, 0xa9)), { name: 'MachineCommandRejected', result: 1 });
  assert.deepEqual(await send(5, bytes(17)), bytes(19, 0));
});

test('command v2 refuses a foreign session, wrong operation, pending HTTP reply and malformed hello', async () => {
  const cases = [
    () => bytes(2, 1, 0, ...token.slice(1), 1, 0, 0, 0, 0),
    () => bytes(2, 2, ...token, 1, 0, 0, 0, 0),
    (frame) => reply(frame, 6),
    (frame) => reply(frame, 0, ...new Array(234).fill(0)),
  ];
  for (const exchange of cases)
    await assert.rejects(commandSession(hello, async (frame) => exchange(frame))(1, bytes()));
  assert.throws(() => commandSession(bytes(0), async () => hello));
  assert.throws(() => commandSession(bytes(2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0), async () => hello));
  assert.throws(() => commandSession(hello.with(0, 1), async () => hello));
});

test('BLE polls past an earlier reply and stops only on the matching definitive reply', async () => {
  const send = commandSession(hello, async (frame) => {
    assert.equal(pendingBleReply(hello, frame), true);
    assert.equal(pendingBleReply(reply(frame, 6), frame), true);
    assert.equal(pendingBleReply(reply(frame, 0), frame), false);
    assert.throws(() => pendingBleReply(bytes(2, 0, 1, ...token.slice(1), 0, 0, 0, 0, 0), frame));
    return reply(frame, 0);
  });
  await send(2, bytes());
});

test('LAN renews a stale op 16 session once and restarts request IDs on the new token', async () => {
  let opens = 0;
  const frames = [];
  const send = await lanCommands(async () => {
    const sequence = ++opens;
    const token = [sequence, 0x21, 0x34, 0x51];
    return commandSession(bytes(2, 0, ...token, 0, 0, 0, 0, 0), async (frame) => {
      frames.push(frame);
      return sequence === 2 ? reply(frame, 0, 51) : reply(frame, 4);
    });
  });
  assert.deepEqual(await send(16, bytes()), bytes(51));
  assert.deepEqual(frames, [
    bytes(2, 16, 1, 0x21, 0x34, 0x51, 1, 0, 0, 0),
    bytes(2, 16, 2, 0x21, 0x34, 0x51, 1, 0, 0, 0),
  ]);
});

test('LAN passes through repeated stale reads, stale shot IDs and stale writes without replaying them', async () => {
  for (const [op, result, attempts] of [[1, 4, 2], [16, 4, 2], [6, 4, 1], [7, 4, 1], [11, 4, 1], [15, 4, 1], [4, 1, 1]]) {
    let opens = 0;
    const operations = [];
    const send = await lanCommands(async () => {
      opens++;
      return async (operation) => { operations.push(operation); throw new MachineCommandRejected(result); };
    });
    await assert.rejects(send(op, bytes(1)), { result });
    assert.equal(opens, attempts);
    assert.deepEqual(operations, Array(attempts).fill(op));
  }
});

test('an interrupted write is never replayed and a caller can reconcile on BLE', async () => {
  const target = machineCommands('A0123456789B');
  const writes = [];
  const ble = [];
  target.attach('lan', 'A0123456789B', {
    request: async (op, payload) => { writes.push([op, ...payload]); throw new Error('reply lost'); }, failed: () => {},
  });
  target.attach('ble', 'A0123456789B', {
    request: async (op) => { ble.push(op); return bytes(98); }, failed: () => {},
  });
  await assert.rejects(target.request(12, bytes(2, 1, 0, 1)), UncertainMachineWrite);
  assert.deepEqual(writes, [[12, 2, 1, 0, 1]]);
  assert.deepEqual(ble, []);
  assert.deepEqual(await target.request(3, bytes()), bytes(98));
  assert.deepEqual(ble, [3]);
});

test('op 16 falls back on transport loss, but not on application rejection', async () => {
  const target = machineCommands('A');
  const calls = [];
  target.attach('ble', 'A', { request: async () => { calls.push('ble'); return bytes(99); }, failed: () => {} });
  target.attach('lan', 'A', { request: async () => { throw new MachineCommandRejected(1); }, failed: () => {} });
  await assert.rejects(target.request(16, bytes()), MachineCommandRejected);
  assert.deepEqual(calls, []);
  target.attach('lan', 'A', { request: async () => { calls.push('lan'); throw new Error('lost'); }, failed: () => {} });
  assert.deepEqual(await target.request(16, bytes()), bytes(99));
  assert.deepEqual(calls, ['lan', 'ble']);
});

test('queued commands are isolated by machine and cannot run after a selection change', async () => {
  const target = machineCommands('A');
  let writes = 0;
  target.attach('lan', 'B', { request: async () => { writes++; return bytes(); }, failed: () => {} });
  await assert.rejects(target.request(1, bytes()), /selected machine/);
  const started = Promise.withResolvers();
  const first = Promise.withResolvers();
  target.attach('ble', 'A', { request: async () => { writes++; started.resolve(); return first.promise; }, failed: () => {} });
  const reading = target.request(1, bytes());
  const queued = target.request(9, bytes(3, 65));
  await started.promise;
  assert.equal(writes, 1);
  target.close();
  first.resolve(bytes(3));
  await assert.rejects(reading);
  await assert.rejects(queued, /selected machine/);
  assert.equal(writes, 1);
});
