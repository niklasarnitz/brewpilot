import assert from 'node:assert/strict';
import test from 'node:test';
import { bleInstall } from '@/lib/ble-install';

const unknown = 'Could not confirm that v1.2.3 booted. Check the running firmware version.';
const rollback = 'Update not confirmed. Expected v1.2.3; the machine is running v1.1.0.';

function restart(t) {
  t.mock.timers.enable({ apis: ['setTimeout'] });
  const settled = [];
  const installation = bleInstall((failure) => settled.push(failure));
  const attempt = { id: 'machine-a', version: 'v1.2.3', transferStartedAt: 10_000 };
  installation.wait(attempt);
  return { attempt, installation, settled };
}

test('restart timeout settles once and later exhaustion or status cannot replace its outcome', (t) => {
  const { attempt, installation, settled } = restart(t);
  t.mock.timers.tick(89_999);
  assert.equal(installation.pending, attempt);
  t.mock.timers.tick(1);
  assert.deepEqual(settled, [unknown]);
  assert.equal(installation.pending, undefined);
  t.mock.timers.tick(3000);
  installation.exhausted('machine-a');
  installation.verifyBle(attempt, 'machine-a', 'v1.2.3', 30_000, 2);
  assert.deepEqual(settled, [unknown]);
});

test('exhaustion settles the pending machine early and cancels its timeout', (t) => {
  const { attempt, installation, settled } = restart(t);
  installation.exhausted('machine-b');
  assert.equal(installation.pending, attempt);
  installation.exhausted('machine-a');
  assert.equal(installation.pending, undefined);
  t.mock.timers.tick(90_000);
  assert.deepEqual(settled, [unknown]);
});

test('fresh BLE info for the selected machine confirms a match even without elapsed app time', (t) => {
  const { attempt, installation, settled } = restart(t);
  installation.verifyBle(undefined, 'machine-a', 'v1.2.3', 10_010, 7); // Info read before the attempt.
  installation.verifyBle(attempt, 'machine-b', 'v1.2.3', 10_010, 7);
  assert.equal(installation.pending, attempt);
  installation.verifyBle(attempt, 'machine-a', 'v1.2.3', 10_010, 7);
  assert.deepEqual(settled, ['']);
  assert.equal(installation.pending, undefined);
});

test('BLE mismatch requires positive proof of a post-transfer boot before reporting rollback', (t) => {
  const { attempt, installation, settled } = restart(t);
  installation.verifyBle(attempt, 'machine-a', 'v1.1.0', 21_000, 10);
  assert.equal(installation.pending, attempt);
  installation.verifyBle(attempt, 'machine-a', 'v1.1.0', 21_001, 10);
  assert.deepEqual(settled, [rollback]);
  installation.exhausted('machine-a');
  t.mock.timers.tick(90_000);
  assert.deepEqual(settled, [rollback]);
});
