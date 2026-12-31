import { test } from 'vitest';
import { bleAdvertisedId, gattAuthorizationRejected, hardwareId, machineLabel, ownName, sharesLabel } from '@/lib/machine-identity';
import { assert } from '@/test/assert';

test('factory ID preserves leading zeros and keeps the BLE scan locator out of Info IDs', () => {
  const locator = 'BrewPilot-M29-00a12Fcd3456';
  assert.strictEqual(bleAdvertisedId(locator), '00A12FCD3456');
  assert.strictEqual(hardwareId('00a12Fcd3456'), '00A12FCD3456');
  assert.strictEqual(hardwareId(locator), undefined);
  assert.strictEqual(hardwareId('Kitchen-00A12FCD3456'), undefined);
  assert.strictEqual(bleAdvertisedId('00A12FCD3456'), undefined);
});

test('a machine without an own name is listed by its model', () => {
  assert.strictEqual(machineLabel({ name: 'BrewPilot-S27-0001ABCDEF23' }), 'Rancilio S27');
  assert.strictEqual(machineLabel({ name: 'BrewPilot-M29-0001ABCDEF23' }), 'La Cimbali M29 Select');
  assert.strictEqual(machineLabel({ name: 'Café ☕' }), 'Café ☕');
  assert.strictEqual(machineLabel({}), 'BrewPilot');
  assert.strictEqual(ownName('BrewPilot-S27-0001ABCDEF23'), '');
  assert.strictEqual(ownName('Kitchen'), 'Kitchen');
  assert.strictEqual(ownName(), '');
  assert.strictEqual(ownName(' Kitchen '), 'Kitchen');
  assert.strictEqual(ownName('\u00A0 '), '');
});

test('only machines listed under the same name need their ID', () => {
  const kitchen = { id: 'a', name: 'Kitchen' };
  assert.strictEqual(sharesLabel(kitchen, [kitchen, { id: 'b', name: 'Bar' }]), false);
  assert.strictEqual(sharesLabel(kitchen, [kitchen, { id: 'b', name: 'Kitchen' }]), true);
  assert.strictEqual(sharesLabel(kitchen, [kitchen, { id: 'b', name: 'Kitchen\u00A0' }]), true);
  assert.strictEqual(sharesLabel({ id: '1', name: 'BrewPilot-S27-000000000001' },
    [{ id: '2', name: 'BrewPilot-S27-000000000002' }]), true);
});

test('only authorization errors count as a rejected pairing', () => {
  for (const error of [{ attErrorCode: 5 }, { attErrorCode: 15 }, { androidErrorCode: 0x89 }])
    assert.strictEqual(gattAuthorizationRejected(Object.assign(new Error('GATT'), error)), true);
  for (const error of [undefined, null, 'GATT', new Error('GATT'), { attErrorCode: 1 }, { androidErrorCode: 0x85 }])
    assert.strictEqual(gattAuthorizationRejected(error), false);
});
