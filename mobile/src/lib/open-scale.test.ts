import { afterEach, test, vi } from 'vitest';
import { holdScale } from '@/lib/open-scale';
import { assert } from '@/test/assert';

afterEach(() => { vi.useRealTimers(); });

const settle = async () => { for (let i = 0; i < 10; ++i) await Promise.resolve(); };

test('the scale is requested again while the page is open and the app is in front, then closed once', async () => {
  vi.useFakeTimers({ toFake: ['setTimeout', 'clearTimeout'] });
  const calls: string[] = [];
  let front = true, fail = false;
  const stop = holdScale({
    open: async () => { calls.push('open'); if (fail) throw new Error('lost'); },
    close: async () => { calls.push('close'); throw new Error('lost'); },
    awake: () => front,
    onOpen: () => calls.push('shown'),
  });
  const next = async () => { vi.advanceTimersByTime(2000); await settle(); return calls.splice(0); };
  await settle();
  assert.deepStrictEqual(calls.splice(0), ['open', 'shown']);
  assert.deepStrictEqual(await next(), ['open', 'shown']);
  fail = true;
  assert.deepStrictEqual(await next(), ['open']);
  fail = false;
  front = false;
  assert.deepStrictEqual(await next(), []);
  front = true;
  assert.deepStrictEqual(await next(), ['open', 'shown']);
  stop();
  assert.deepStrictEqual(await next(), ['close']);
  assert.deepStrictEqual(await next(), []);
});

test('a page closed during a request does not ask again', async () => {
  vi.useFakeTimers({ toFake: ['setTimeout', 'clearTimeout'] });
  const calls: string[] = [];
  const reply = Promise.withResolvers<undefined>();
  const stop = holdScale({
    open: () => { calls.push('open'); return reply.promise; },
    close: async () => { calls.push('close'); },
    awake: () => true,
    onOpen: () => calls.push('shown'),
  });
  stop();
  reply.resolve(undefined);
  await settle();
  vi.advanceTimersByTime(60_000);
  await settle();
  assert.deepStrictEqual(calls, ['open', 'close']);
});
