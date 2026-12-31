import { afterEach, expect, test, vi } from 'vitest';
import { bleRecovery } from '@/lib/ble-recovery';
import { createCommandRouter } from '@/lib/machine-commands';
import { assert } from '@/test/assert';

afterEach(() => { vi.useRealTimers(); });

test('a retried connection replaces the link, and events from the dead one are ignored', async () => {
  vi.useFakeTimers({ toFake: ['setTimeout', 'clearTimeout'] });
  const router = createCommandRouter('A');
  const attempts: { end: Parameters<Parameters<typeof bleRecovery>[0]>[1]; signal: AbortSignal }[] = [];
  const bluetooth = bleRecovery((signal, end) => {
    const attempt = attempts.length + 1;
    attempts.push({ signal, end });
    const detach = router.attach('A', { request: async () => Uint8Array.of(attempt), failed: () => end(1500) });
    signal.addEventListener('abort', detach);
  });
  bluetooth.start();
  assert.deepStrictEqual(await router.request(5, Uint8Array.of(1)), Uint8Array.of(1));
  attempts[0].end(1500);
  assert.strictEqual(attempts[0].signal.aborted, true);
  await expect(router.request(5, Uint8Array.of(1))).rejects.toThrow(/selected machine/);
  vi.advanceTimersByTime(1500);
  assert.strictEqual(attempts.length, 2);
  attempts[0].end(1500); // Late event from the dead connection must not tear down its replacement.
  assert.deepStrictEqual(await router.request(5, Uint8Array.of(1)), Uint8Array.of(2));
  attempts[1].end(1500);
  bluetooth.stop();
  vi.advanceTimersByTime(1500);
  assert.strictEqual(attempts.length, 2);
});
