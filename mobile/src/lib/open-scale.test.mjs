import assert from 'node:assert/strict';
import test from 'node:test';
import { holdScale } from '@/lib/open-scale';

const settle = async () => { for (let i = 0; i < 10; ++i) await Promise.resolve(); };

test('the scale is requested again while the page is open and the app is in front, then closed once', async (t) => {
  t.mock.timers.enable({ apis: ['setTimeout'] });
  const calls = [];
  let front = true, fail = false;
  const stop = holdScale({
    open: async () => { calls.push('open'); if (fail) throw new Error('lost'); },
    close: async () => { calls.push('close'); throw new Error('lost'); },
    awake: () => front,
    onOpen: () => calls.push('shown'),
  });
  const next = async () => { t.mock.timers.tick(2000); await settle(); return calls.splice(0); };
  await settle();
  assert.deepEqual(calls.splice(0), ['open', 'shown']);
  assert.deepEqual(await next(), ['open', 'shown']);
  fail = true;
  assert.deepEqual(await next(), ['open']);
  fail = false;
  front = false;
  assert.deepEqual(await next(), []);
  front = true;
  assert.deepEqual(await next(), ['open', 'shown']);
  stop();
  assert.deepEqual(await next(), ['close']);
  assert.deepEqual(await next(), []);
});

test('a page closed during a request does not ask again', async (t) => {
  t.mock.timers.enable({ apis: ['setTimeout'] });
  const calls = [];
  let reply;
  const stop = holdScale({
    open: () => { calls.push('open'); return new Promise((resolve) => { reply = resolve; }); },
    close: async () => { calls.push('close'); },
    awake: () => true,
    onOpen: () => calls.push('shown'),
  });
  stop();
  reply();
  await settle();
  t.mock.timers.tick(60_000);
  await settle();
  assert.deepEqual(calls, ['open', 'close']);
});
