import assert from 'node:assert/strict';
import test from 'node:test';
import { bleInstall } from './ble-install.ts';
import { commandAvailability } from './machine-commands.ts';

const unknown = 'Could not confirm that v1.2.3 booted. Check the running firmware version.';
const rollback = 'Update not confirmed. Expected v1.2.3; the machine is running v1.1.0.';

function restart(t) {
  t.mock.timers.enable({ apis: ['setTimeout'] });
  const settled = [];
  const installation = bleInstall((failure) => settled.push(failure));
  const attempt = { id: 'machine-a', version: 'v1.2.3', transferStartedAt: 10000 };
  installation.wait(attempt);
  return { attempt, installation, settled };
}

test('restart timeout unlocks commands and later exhaustion or status cannot replace its outcome', async (t) => {
  const { attempt, installation, settled } = restart(t);
  t.mock.timers.tick(89999);
  assert.equal(installation.pending, attempt);
  for (const available of [[], ['ble'], ['lan'], ['lan', 'ble']]) {
    assert.deepEqual(commandAvailability(available, !!installation.pending), {
      transport: available[0], commandsOnline: false,
    });
  }
  t.mock.timers.tick(1);
  assert.deepEqual(settled, [unknown]);
  for (const available of [[], ['ble'], ['lan'], ['lan', 'ble']]) {
    assert.deepEqual(commandAvailability(available, !!installation.pending), {
      transport: available[0], commandsOnline: available.length > 0,
    });
  }
  t.mock.timers.tick(3000);
  installation.exhausted('machine-a');
  installation.verifyBle(attempt, 'machine-a', 'v1.2.3', 30000, 2);
  await installation.verifyLan('machine-a', 30000, 2, new AbortController().signal, async () => 'v1.1.0');
  assert.deepEqual(settled, [unknown]);
});

test('exhaustion settles the pending machine early and cancels its timeout', (t) => {
  const { attempt, installation, settled } = restart(t);
  installation.exhausted('machine-b');
  assert.equal(installation.pending, attempt);
  installation.exhausted('machine-a');
  assert.equal(installation.pending, undefined);
  t.mock.timers.tick(90000);
  assert.deepEqual(settled, [unknown]);
});

test('fresh BLE info for the selected machine confirms a match even without elapsed app time', (t) => {
  const { attempt, installation, settled } = restart(t);
  installation.verifyBle(undefined, 'machine-a', 'v1.2.3', 10010, 7); // Info read before the attempt.
  installation.verifyBle(attempt, 'machine-b', 'v1.2.3', 10010, 7);
  assert.equal(installation.pending, attempt);
  installation.verifyBle(attempt, 'machine-a', 'v1.2.3', 10010, 7);
  assert.deepEqual(settled, ['']);
  assert.equal(installation.pending, undefined);
});

test('BLE mismatch requires positive proof of a post-transfer boot before reporting rollback', (t) => {
  const { attempt, installation, settled } = restart(t);
  installation.verifyBle(attempt, 'machine-a', 'v1.1.0', 21000, 10);
  assert.equal(installation.pending, attempt);
  installation.verifyBle(attempt, 'machine-a', 'v1.1.0', 21001, 10);
  assert.deepEqual(settled, [rollback]);
  installation.exhausted('machine-a');
  t.mock.timers.tick(90000);
  assert.deepEqual(settled, [rollback]);
});

test('LAN skips old boots, retries a failed health read, and ignores a cancelled connection', async (t) => {
  const { attempt, installation, settled } = restart(t);
  const firstLink = new AbortController();
  let reads = 0;
  const version = async () => { reads++; return 'v1.2.3'; };
  await installation.verifyLan('machine-a', 21000, 10, firstLink.signal, version);
  await installation.verifyLan('machine-b', 21001, 10, firstLink.signal, version);
  assert.equal(reads, 0);
  const health = Promise.withResolvers();
  const checking = installation.verifyLan('machine-a', 21001, 10, firstLink.signal, () => health.promise);
  firstLink.abort();
  health.resolve('v1.1.0');
  await checking;
  const { signal } = new AbortController();
  await installation.verifyLan('machine-a', 21001, 10, signal, async () => { throw new Error('No response'); });
  assert.equal(installation.pending, attempt);
  await installation.verifyLan('machine-a', 21001, 10, signal, version);
  assert.equal(reads, 1);
  assert.deepEqual(settled, ['']);
});

test('a health read started for an earlier install cannot settle its replacement', async (t) => {
  const { attempt, installation, settled } = restart(t);
  const { signal } = new AbortController();
  const health = Promise.withResolvers();
  const checking = installation.verifyLan('machine-a', 22000, 2, signal, () => health.promise);
  installation.wait({ ...attempt, version: 'v1.2.4' });
  health.resolve('v1.2.3');
  await checking;
  assert.equal(installation.pending.version, 'v1.2.4');
  assert.deepEqual(settled, []);
  await installation.verifyLan('machine-a', 22000, 2, signal, async () => 'v1.1.0');
  assert.match(settled[0], /Expected v1\.2\.4; the machine is running v1\.1\.0/);
});
