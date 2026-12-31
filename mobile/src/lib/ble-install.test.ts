import { afterEach, test, vi } from 'vitest';
import { bleInstall } from '@/lib/ble-install';
import { assert } from '@/test/assert';

afterEach(() => { vi.useRealTimers(); });

const unknown = 'Could not confirm that v1.2.3 booted. Check the running firmware version.';
const rollback = 'Update not confirmed. Expected v1.2.3; the machine is running v1.1.0.';

function restart() {
  vi.useFakeTimers({ toFake: ['setTimeout', 'clearTimeout'] });
  const settled: string[] = [];
  const installation = bleInstall((failure) => settled.push(failure));
  const attempt = { id: 'machine-a', version: 'v1.2.3', transferStartedAt: 10_000 };
  installation.wait(attempt);
  return { attempt, installation, settled };
}

test('restart timeout settles once and later exhaustion or status cannot replace its outcome', () => {
  const { attempt, installation, settled } = restart();
  vi.advanceTimersByTime(89_999);
  assert.strictEqual(installation.pending, attempt);
  vi.advanceTimersByTime(1);
  assert.deepStrictEqual(settled, [unknown]);
  assert.strictEqual(installation.pending, undefined);
  vi.advanceTimersByTime(3000);
  installation.exhausted('machine-a');
  installation.verifyBle(attempt, 'machine-a', 'v1.2.3', 30_000, 2);
  assert.deepStrictEqual(settled, [unknown]);
});

test('exhaustion settles the pending machine early and cancels its timeout', () => {
  const { attempt, installation, settled } = restart();
  installation.exhausted('machine-b');
  assert.strictEqual(installation.pending, attempt);
  installation.exhausted('machine-a');
  assert.strictEqual(installation.pending, undefined);
  vi.advanceTimersByTime(90_000);
  assert.deepStrictEqual(settled, [unknown]);
});

test('fresh BLE info for the selected machine confirms a match even without elapsed app time', () => {
  const { attempt, installation, settled } = restart();
  installation.verifyBle(undefined, 'machine-a', 'v1.2.3', 10_010, 7); // Info read before the attempt.
  installation.verifyBle(attempt, 'machine-b', 'v1.2.3', 10_010, 7);
  assert.strictEqual(installation.pending, attempt);
  installation.verifyBle(attempt, 'machine-a', 'v1.2.3', 10_010, 7);
  assert.deepStrictEqual(settled, ['']);
  assert.strictEqual(installation.pending, undefined);
});

test('BLE mismatch requires positive proof of a post-transfer boot before reporting rollback', () => {
  const { attempt, installation, settled } = restart();
  installation.verifyBle(attempt, 'machine-a', 'v1.1.0', 21_000, 10);
  assert.strictEqual(installation.pending, attempt);
  installation.verifyBle(attempt, 'machine-a', 'v1.1.0', 21_001, 10);
  assert.deepStrictEqual(settled, [rollback]);
  installation.exhausted('machine-a');
  vi.advanceTimersByTime(90_000);
  assert.deepStrictEqual(settled, [rollback]);
});
