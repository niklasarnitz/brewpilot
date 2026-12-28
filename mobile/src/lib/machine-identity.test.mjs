import test from 'node:test';
import assert from 'node:assert/strict';
import { advertisedName, bleAdvertisedId, gattAuthorizationRejected, hardwareId, machineLabel, ownName, sharesLabel } from '@/lib/machine-identity';

test('factory ID preserves leading zeros and keeps the BLE scan locator out of Info IDs', () => {
  const locator = 'BrewPilot-M29-00a12Fcd3456';
  assert.equal(bleAdvertisedId(locator), '00A12FCD3456');
  assert.equal(hardwareId('00a12Fcd3456'), '00A12FCD3456');
  assert.equal(hardwareId(locator), undefined);
  assert.equal(hardwareId('Kitchen-00A12FCD3456'), undefined);
  assert.equal(bleAdvertisedId('00A12FCD3456'), undefined);
});

test('a machine without an own name is listed by its model', () => {
  assert.equal(machineLabel({ name: 'BrewPilot-S27-0001ABCDEF23' }), 'Rancilio S27');
  assert.equal(machineLabel({ name: 'BrewPilot-M29-0001ABCDEF23' }), 'La Cimbali M29 Select');
  assert.equal(machineLabel({ name: 'Café ☕' }), 'Café ☕');
  assert.equal(machineLabel({}), 'BrewPilot');
  assert.equal(ownName('BrewPilot-S27-0001ABCDEF23'), '');
  assert.equal(ownName('Kitchen'), 'Kitchen');
  assert.equal(ownName(), '');
  assert.equal(ownName(' Kitchen '), 'Kitchen');
  assert.equal(ownName('\u00a0 '), '');
  assert.equal(machineLabel({ name: advertisedName('0001ABCDEF23', 'Rancilio S27') }), 'Rancilio S27');
  assert.equal(machineLabel({ name: advertisedName('0001ABCDEF23', 'La Cimbali M29 Select') }), 'La Cimbali M29 Select');
});

test('only machines listed under the same name need their ID', () => {
  const kitchen = { id: 'a', name: 'Kitchen' };
  assert.equal(sharesLabel(kitchen, [kitchen, { id: 'b', name: 'Bar' }]), false);
  assert.equal(sharesLabel(kitchen, [kitchen, { id: 'b', name: 'Kitchen' }]), true);
  assert.equal(sharesLabel(kitchen, [kitchen, { id: 'b', name: 'Kitchen\u00a0' }]), true);
  assert.equal(sharesLabel({ id: '1', name: 'BrewPilot-S27-000000000001' },
    [{ id: '2', name: 'BrewPilot-S27-000000000002' }]), true);
});

test('only authorization errors count as a rejected pairing', () => {
  for (const error of [{ attErrorCode: 5 }, { attErrorCode: 15 }, { androidErrorCode: 0x89 }])
    assert.equal(gattAuthorizationRejected(Object.assign(new Error('GATT'), error)), true);
  for (const error of [undefined, null, 'GATT', new Error('GATT'), { attErrorCode: 1 }, { androidErrorCode: 0x85 }])
    assert.equal(gattAuthorizationRejected(error), false);
});
