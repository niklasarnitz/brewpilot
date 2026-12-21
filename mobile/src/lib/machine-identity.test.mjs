import test from 'node:test';
import assert from 'node:assert/strict';
import {
  bleAdvertisedId, decodeEnrollment, decodeSavedLanEnrollment, hardwareId, lanIPv4,
  pollLanEnrollment, updateLanEnrollment,
} from './machine-identity.ts';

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

test('BLE enrollment polls pending and retryable failures before accepting the complete ready value', async () => {
  const digest = Uint8Array.from({ length: 32 }, (_, i) => 255 - i);
  const bearer = 'abcdef0123456789'.repeat(4);
  const ready = Uint8Array.of(1, 0, ...digest, ...new TextEncoder().encode(bearer));
  const replies = [Uint8Array.of(1, 2), Uint8Array.of(1, 1), ready];
  let pauses = 0;
  const enrolled = await pollLanEnrollment(async () => replies.shift(), async () => { pauses++; }, () => {});
  assert.deepEqual(enrolled, { digest, bearer });
  assert.equal(pauses, 2);
  assert.throws(() => decodeEnrollment(ready.slice(0, -1)));
  ready[97] = 65;
  assert.throws(() => decodeEnrollment(ready));
});

test('corrupt machine identity and unauthorized BLE enrollment terminate without retry', async () => {
  const cases = [
    ['identity', async () => Uint8Array.of(1, 3)],
    ['unauthorized', async () => Uint8Array.of(0)],
    ['unauthorized', async () => { throw Object.assign(new Error('GATT'), { attErrorCode: 15 }); }],
    ['unauthorized', async () => { throw Object.assign(new Error('GATT'), { androidErrorCode: 0x89 }); }],
  ];
  for (const [reason, read] of cases) {
    await assert.rejects(pollLanEnrollment(read, async () => assert.fail('terminal reply retried'), () => {}), { reason });
  }
});

test('only an absent SecureStore entry counts as missing', () => {
  const value = { pin: `${'a'.repeat(42)}E=`, bearer: '1'.repeat(64) };
  assert.deepEqual(decodeSavedLanEnrollment(JSON.stringify(value)), value);
  assert.equal(decodeSavedLanEnrollment(null), undefined);
  for (const raw of ['', '{', 'null', '{}', JSON.stringify({ ...value, pin: 'invalid' })])
    assert.throws(() => decodeSavedLanEnrollment(raw));
});

test('only a missing entry or explicit confirmation can enroll Wi-Fi credentials over BLE', async () => {
  const { signal } = new AbortController();
  const replacement = { pin: 'new' };
  const saved = [];
  let reads = 0;
  const read = async () => { reads++; return replacement; };
  const save = async (value) => { saved.push(value); };
  for (const old of [undefined, { value: { pin: 'old' } }]) {
    assert.equal(await updateLanEnrollment(old, false, signal, read, save), undefined);
    assert.equal(reads, saved.length);
    assert.equal(await updateLanEnrollment(old, true, signal, read, save), replacement);
  }
  assert.equal(await updateLanEnrollment({ value: undefined }, false, signal, read, save), replacement);
  assert.equal(reads, 3);
  assert.deepEqual(saved, Array(3).fill(replacement));
});

test('failed or canceled BLE enrollment leaves saved credentials alone', async () => {
  const control = new AbortController();
  const writes = [];
  const save = async (value) => { writes.push(value); };
  await assert.rejects(updateLanEnrollment(undefined, true, control.signal, async () => {
    throw new Error('BLE failed');
  }, save), /BLE failed/);
  await updateLanEnrollment(undefined, true, control.signal, async () => {
    control.abort();
    return { pin: 'new' };
  }, save);
  assert.deepEqual(writes, []);
});
