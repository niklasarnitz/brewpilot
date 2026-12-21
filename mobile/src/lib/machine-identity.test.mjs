import test from 'node:test';
import assert from 'node:assert/strict';
import { bleAdvertisedId, decodeEnrollment, hardwareId, lanIPv4 } from './machine-identity.ts';

test('factory ID preserves leading zeros and keeps the BLE scan locator out of Info and mDNS IDs', () => {
  const locator = 'BrewPilot-M29-00a12Fcd3456';
  assert.equal(bleAdvertisedId(locator), '00A12FCD3456');
  assert.equal(hardwareId('00a12Fcd3456'), '00A12FCD3456');
  assert.equal(hardwareId(locator), undefined);
  assert.equal(hardwareId('Kitchen-00A12FCD3456'), undefined);
  assert.equal(bleAdvertisedId('00A12FCD3456'), undefined);
});

test('manual IPv4 does not accept a URL, a port or ambiguous numeric address', () => {
  assert.equal(lanIPv4(' 192.168.1.9 '), '192.168.1.9');
  for (const address of ['10.0.0.256', '10.2.01.9', 'https://10.0.0.9', '10.0.0.9:443'])
    assert.equal(lanIPv4(address), undefined);
});

test('BLE enrollment yields the DER digest and bearer only from the complete ready value', () => {
  const digest = Uint8Array.from({ length: 32 }, (_, i) => 255 - i);
  const bearer = 'abcdef0123456789'.repeat(4);
  const ready = Uint8Array.of(1, 0, ...digest, ...new TextEncoder().encode(bearer));
  assert.deepEqual(decodeEnrollment(ready), { digest, bearer });
  assert.equal(decodeEnrollment(Uint8Array.of(1, 1)), undefined);
  assert.throws(() => decodeEnrollment(Uint8Array.of(1, 2)));
  assert.throws(() => decodeEnrollment(ready.slice(0, -1)));
  ready[97] = 65;
  assert.throws(() => decodeEnrollment(ready));
});
