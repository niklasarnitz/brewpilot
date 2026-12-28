import assert from 'node:assert/strict';
import test from 'node:test';
import { bleRecovery } from '@/lib/ble-recovery';
import { createCommandRouter } from '@/lib/machine-commands';

test('a retried connection replaces the link, and events from the dead one are ignored', async ({ mock }) => {
  mock.timers.enable({ apis: ['setTimeout'] });
  const router = createCommandRouter('A');
  const attempts = [];
  const bluetooth = bleRecovery((signal, end) => {
    const attempt = attempts.length + 1;
    attempts.push({ signal, end });
    const detach = router.attach('A', { request: async () => Uint8Array.of(attempt), failed: () => end(1500) });
    signal.addEventListener('abort', detach);
  });
  bluetooth.start();
  assert.deepEqual(await router.request(5, Uint8Array.of(1)), Uint8Array.of(1));
  attempts[0].end(1500);
  assert.equal(attempts[0].signal.aborted, true);
  await assert.rejects(router.request(5, Uint8Array.of(1)), /selected machine/);
  mock.timers.tick(1500);
  assert.equal(attempts.length, 2);
  attempts[0].end(1500); // Late event from the dead connection must not tear down its replacement.
  assert.deepEqual(await router.request(5, Uint8Array.of(1)), Uint8Array.of(2));
  attempts[1].end(1500);
  bluetooth.stop();
  mock.timers.tick(1500);
  assert.equal(attempts.length, 2);
});
