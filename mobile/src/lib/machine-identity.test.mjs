import test from 'node:test';
import assert from 'node:assert/strict';
import { bleAdvertisedId, gattAuthorizationRejected, hardwareId } from '@/lib/machine-identity';

test('factory ID preserves leading zeros and keeps the BLE scan locator out of Info IDs', () => {
  const locator = 'BrewPilot-M29-00a12Fcd3456';
  assert.equal(bleAdvertisedId(locator), '00A12FCD3456');
  assert.equal(hardwareId('00a12Fcd3456'), '00A12FCD3456');
  assert.equal(hardwareId(locator), undefined);
  assert.equal(hardwareId('Kitchen-00A12FCD3456'), undefined);
  assert.equal(bleAdvertisedId('00A12FCD3456'), undefined);
});

test('only authorization errors count as a rejected pairing', () => {
  for (const error of [{ attErrorCode: 5 }, { attErrorCode: 15 }, { androidErrorCode: 0x89 }])
    assert.equal(gattAuthorizationRejected(Object.assign(new Error('GATT'), error)), true);
  for (const error of [undefined, null, 'GATT', new Error('GATT'), { attErrorCode: 1 }, { androidErrorCode: 0x85 }])
    assert.equal(gattAuthorizationRejected(error), false);
});
