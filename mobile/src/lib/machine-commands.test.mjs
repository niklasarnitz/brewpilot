import assert from 'node:assert/strict';
import test from 'node:test';
import {
  commandSession, createCommandRouter, MachineCommandRejected, pendingBleReply, UncertainMachineWrite,
} from '@/lib/machine-commands';

const bytes = (...values) => Uint8Array.of(...values);
const token = [0x78, 0x56, 0x34, 0x92];
const hello = bytes(2, 0, ...token, 0, 0, 0, 0, 0);
const reply = (frame, result, ...payload) => bytes(...frame.slice(0, 10), result, ...payload);

test('command v2 emits little-endian envelopes and consumes an ID even on dispatcher rejection', async () => {
  let count = 0;
  const send = commandSession(hello, async (frame) => {
    count++;
    if (count === 1) {
      assert.deepEqual(frame, bytes(2, 9, ...token, 1, 0, 0, 0, 2, 0xC3, 0xA9));
      return reply(frame, 1);
    }
    assert.deepEqual(frame, bytes(2, 5, ...token, 2, 0, 0, 0, 17));
    return reply(frame, 0, 19, 0);
  });
  await assert.rejects(send(9, bytes(2, 0xC3, 0xA9)), { name: 'MachineCommandRejected', result: 1 });
  assert.deepEqual(await send(5, bytes(17)), bytes(19, 0));
});

test('command v2 refuses a foreign session, wrong operation, pending reply and malformed hello', async () => {
  const cases = [
    () => bytes(2, 1, 0, ...token.slice(1), 1, 0, 0, 0, 0),
    () => bytes(2, 2, ...token, 1, 0, 0, 0, 0),
    (frame) => reply(frame, 6),
    (frame) => reply(frame, 0, ...Array.from({ length: 234 }, () => 0)),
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

test('an interrupted write is never replayed and a caller can reconcile after reconnecting', async () => {
  const target = createCommandRouter('A0123456789B');
  const calls = [];
  let failures = 0;
  target.attach('A0123456789B', {
    request: async (op, payload) => { calls.push([op, ...payload]); throw new Error('reply lost'); }, failed: () => { failures++; },
  });
  await assert.rejects(target.request(12, bytes(2, 1, 0, 1)), UncertainMachineWrite);
  assert.equal(failures, 1);
  await assert.rejects(target.request(3, bytes()), /selected machine/);
  assert.deepEqual(calls, [[12, 2, 1, 0, 1]]);
  target.attach('A0123456789B', { request: async (op) => { calls.push([op]); return bytes(98); }, failed: () => {} });
  assert.deepEqual(await target.request(3, bytes()), bytes(98));
  assert.deepEqual(calls, [[12, 2, 1, 0, 1], [3]]);
});

test('a rejected command keeps the link, and a duplicate leaves a write uncertain', async () => {
  const target = createCommandRouter('A');
  let result = 1;
  target.attach('A', {
    request: async () => { throw new MachineCommandRejected(result); }, failed: () => assert.fail('link was dropped'),
  });
  await assert.rejects(target.request(16, bytes()), MachineCommandRejected);
  await assert.rejects(target.request(7, bytes()), MachineCommandRejected);
  result = 5;
  await assert.rejects(target.request(16, bytes()), MachineCommandRejected);
  await assert.rejects(target.request(7, bytes()), UncertainMachineWrite);
});

test('queued commands are isolated by machine and cannot run after a selection change', async () => {
  const target = createCommandRouter('A');
  let writes = 0;
  target.attach('B', { request: async () => { writes++; return bytes(); }, failed: () => {} });
  await assert.rejects(target.request(1, bytes()), /selected machine/);
  const started = Promise.withResolvers();
  const first = Promise.withResolvers();
  target.attach('A', { request: async () => { writes++; started.resolve(); return first.promise; }, failed: () => {} });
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
