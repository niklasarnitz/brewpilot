import assert from 'node:assert/strict';
import test from 'node:test';
import { decodeLanFirmware, encodeFirmwareTicket, lanFirmwareOffer, reconcileFirmware } from './lan-firmware.ts';

const ticket = '0123456789abcdef'.repeat(2);
const another = 'fedcba9876543210'.repeat(2);
const wire = {
  installed_version: 'v1.4.2', latest_version: 'v1.5.0', release_summary: 'Brew timing: café',
  release_url: 'https://github.com/example/releases/tag/v1.5.0', phase: 'idle', update_percentage: null,
  ready: true, check_failed: false, install_result: 0, ticket, request_id: null,
};
const bytes = (changes = {}) => Buffer.from(JSON.stringify({ ...wire, ...changes }), 'utf8');
const read = (changes) => decodeLanFirmware(bytes(changes));

test('firmware status accepts exact encoded and decoded limits and rejects malformed or oversized data', () => {
  const full = bytes({ release_summary: '日'.repeat(85) });
  const padding = Buffer.alloc(4096 - full.length, ' ');
  assert.equal(decodeLanFirmware(Buffer.concat([full, padding])).summary, '日'.repeat(85));
  assert.throws(() => decodeLanFirmware(Buffer.concat([full, padding, Buffer.from(' ')])), /too large/);
  const malformed = bytes();
  malformed[malformed.indexOf(Buffer.from('café'))] = 0xff;
  assert.throws(() => decodeLanFirmware(malformed));
  for (const changes of [
    { release_summary: '日'.repeat(86) }, { latest_version: 'x'.repeat(97) },
    { release_url: 'https://example.com/é' }, { phase: 'done' }, { update_percentage: 100.5 },
    { update_percentage: 101 }, { ready: 1 }, { request_id: 'A'.repeat(32) },
    { ticket: `${ticket}\n` }, { install_result: '10' },
  ]) assert.throws(() => read(changes), /Invalid firmware status/);
});

test('a new confirmation needs a distinct, ready offer and sends literal ASCII ticket bytes', () => {
  const confirmed = { version: 'v1.5.0', ticket };
  assert.deepEqual(lanFirmwareOffer(read()), confirmed);
  assert.deepEqual(Buffer.from(encodeFirmwareTicket(confirmed.ticket)), Buffer.from(ticket, 'ascii'));
  assert.throws(() => encodeFirmwareTicket(ticket.toUpperCase()), /Invalid firmware ticket/);
  assert.equal(lanFirmwareOffer(read(), ticket), undefined);
  assert.equal(lanFirmwareOffer(read({ ticket: another, ready: false }), ticket), undefined);
  assert.equal(lanFirmwareOffer(read({ ticket: another, phase: 'installing' }), ticket), undefined);
  assert.equal(lanFirmwareOffer(read({ ticket: another, installed_version: 'v1.5.0' }), ticket), undefined);
  assert.deepEqual(lanFirmwareOffer(read({ ticket: another }), ticket), { version: 'v1.5.0', ticket: another });
});

test('lost accepted reply reconciles the original ticket and rebooted version without trusting another install', () => {
  const confirmed = lanFirmwareOffer(read());
  assert.equal(reconcileFirmware(confirmed, read({ request_id: another, phase: 'installing', update_percentage: 39 })), 'unconfirmed');
  assert.equal(reconcileFirmware(confirmed, read({ request_id: ticket, phase: 'installing', update_percentage: 39 })), 'installing');
  assert.equal(reconcileFirmware(confirmed, read({ request_id: ticket, install_result: 10 })), 'restarting');
  assert.equal(reconcileFirmware(confirmed, read({ request_id: ticket, install_result: 11 })), 'failed');
  assert.equal(reconcileFirmware(confirmed, read({ request_id: null })), 'unconfirmed');
  assert.equal(reconcileFirmware(confirmed, read({ request_id: null, installed_version: 'v1.5.0', latest_version: 'v1.6.0' })), 'installed');
});
