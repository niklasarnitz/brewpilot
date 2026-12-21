import assert from 'node:assert/strict';
import test from 'node:test';
import { bleRecovery } from './ble-recovery.ts';
import { machineCommands } from './machine-commands.ts';
import { machineDiscovery } from './machine-discovery.ts';

test('BLE recovers while LAN stays usable, then takes over if LAN drops', async ({ mock }) => {
  mock.timers.enable({ apis: ['setTimeout'] });
  const router = machineCommands('A');
  const dropLan = router.attach('lan', 'A', { request: async () => Uint8Array.of(42), failed: () => {} });
  const attempts = [];
  const bluetooth = bleRecovery((signal, end) => {
    const attempt = attempts.length + 1;
    attempts.push({ signal, end });
    const detach = router.attach('ble', 'A', { request: async () => Uint8Array.of(attempt), failed: () => end(1500) });
    signal.addEventListener('abort', detach);
  });
  bluetooth.start();
  attempts[0].end(1500);
  assert.equal(attempts[0].signal.aborted, true);
  assert.deepEqual(await router.request(5, Uint8Array.of(1)), Uint8Array.of(42));
  mock.timers.tick(1500);
  assert.equal(attempts.length, 2);
  attempts[0].end(1500); // Late event from the dead connection must not tear down its replacement.
  dropLan();
  assert.deepEqual(await router.request(5, Uint8Array.of(1)), Uint8Array.of(2));
  attempts[1].end(1500);
  bluetooth.stop();
  mock.timers.tick(1500);
  assert.equal(attempts.length, 2);
});

test('browsing can renew a BLE endpoint past its initial lease and stops on cancel', ({ mock }) => {
  mock.timers.enable({ apis: ['setInterval', 'setTimeout'] });
  const registry = machineDiscovery();
  let now = 0;
  const bluetooth = bleRecovery((signal) => {
    const advertise = () => registry.observe({ id: 'A', transport: 'ble', address: 'radio', observedAt: now, expiresAt: now + 30000 });
    advertise();
    const timer = setInterval(() => { now += 10000; advertise(); }, 10000);
    signal.addEventListener('abort', () => clearInterval(timer));
  });
  bluetooth.start();
  for (let i = 0; i < 4; i++) mock.timers.tick(10000);
  assert.deepEqual(registry.list(40000)[0].endpoints, [{ transport: 'ble', address: 'radio', expiresAt: 70000 }]);
  bluetooth.stop();
  mock.timers.tick(40000);
  assert.deepEqual(registry.list(80000)[0].endpoints, []);
});
