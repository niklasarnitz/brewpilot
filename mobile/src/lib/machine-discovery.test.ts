import { test } from 'vitest';
import { machineDiscovery } from '@/lib/machine-discovery';
import { assert } from '@/test/assert';

test('machines that share a name stay apart by hardware ID', () => {
  const discovery = machineDiscovery();
  discovery.observe('a', 'BrewPilot', 30);
  discovery.observe('b', 'BrewPilot', 25);
  assert.deepStrictEqual(discovery.nearby(4), [{ id: 'a', name: 'BrewPilot' }, { id: 'b', name: 'BrewPilot' }]);
});

test('a machine leaves the list at expiry unless it is seen again', () => {
  const discovery = machineDiscovery();
  discovery.observe('a', 'BrewPilot', 30);
  assert.strictEqual(discovery.nearby(29).length, 1);
  assert.deepStrictEqual(discovery.nearby(30), []);
  discovery.observe('a', 'Kitchen', 60);
  assert.deepStrictEqual(discovery.nearby(30), [{ id: 'a', name: 'Kitchen' }]);
});

test('remembered machines are listed only once seen, and before new ones', () => {
  const discovery = machineDiscovery([{ id: 'a', name: 'Kitchen' }]);
  discovery.observe('b', 'BrewPilot', 30);
  assert.deepStrictEqual(discovery.nearby(0), [{ id: 'b', name: 'BrewPilot' }]);
  discovery.observe('a', 'Kitchen', 30);
  assert.deepStrictEqual(discovery.nearby(0).map(({ id }) => id), ['a', 'b']);
});
