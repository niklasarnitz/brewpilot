import test from 'node:test';
import assert from 'node:assert/strict';
import { androidUpdateUrl, appUpdateUrl, shouldOfferFirmware } from './app-update.ts';

test('app update link: Android opens releases, iOS only with a TestFlight link', () => {
  assert.equal(appUpdateUrl('android', null), androidUpdateUrl);
  assert.equal(appUpdateUrl('ios', null), null);
  assert.equal(appUpdateUrl('ios', 'https://testflight.apple.com/join/x'), 'https://testflight.apple.com/join/x');
  assert.equal(appUpdateUrl('web', 'x'), null);
});

test('firmware screen opens only for an older machine with a ready release and an idle machine', () => {
  assert.equal(shouldOfferFirmware('machine-older', true, true), true);
  assert.equal(shouldOfferFirmware('machine-older', false, true), false);
  assert.equal(shouldOfferFirmware('machine-older', true, false), false);
  assert.equal(shouldOfferFirmware('current', true, true), false);
  assert.equal(shouldOfferFirmware('app-older', true, true), false);
});
