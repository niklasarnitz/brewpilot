import assert from 'node:assert/strict';
import test from 'node:test';
import { decodeLanFirmware, encodeFirmwareTicket, lanFirmwareOffer, reconcileFirmware, reconcileFirmwareFromBle } from './lan-firmware.ts';

const ticket = '0123456789abcdef'.repeat(2);
const another = 'fedcba9876543210'.repeat(2);
const wire = {
  installed_version: 'v1.4.2', latest_version: 'v1.5.0', release_summary: 'Brew timing: café',
  release_url: 'https://github.com/example/releases/tag/v1.5.0', phase: 'idle', update_percentage: null,
  ready: true, check_failed: false, install_result: 0, ticket, request_id: null,
  boot_id: 222, boot_confirmed: true,
};
const bytes = (changes = {}) => Buffer.from(JSON.stringify({ ...wire, ...changes }), 'utf8');
const read = (changes) => decodeLanFirmware(bytes(changes));
const attempt = {
  id: '123456ABCDEF', offer: { version: 'v1.5.0', ticket }, startedAt: 200,
  bootId: 222, installedBefore: 'v1.4.2', admitted: false, stage: 'unconfirmed',
};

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
    { ticket: `${ticket}\n` }, { install_result: '10' }, { boot_id: -1 }, { boot_id: 0x100000000 },
    { boot_id: 1.5 }, { boot_id: '222' }, { boot_confirmed: 1 },
  ]) assert.throws(() => read(changes), /Invalid firmware status/);
  assert.equal(read({ boot_id: 0xffffffff }).bootId, 0xffffffff);
  assert.equal(read({ boot_id: undefined, boot_confirmed: undefined }).bootConfirmed, undefined);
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
  assert.equal(reconcileFirmware(attempt, read({ request_id: another, phase: 'installing', update_percentage: 39 })), attempt);
  const installing = reconcileFirmware(attempt, read({ request_id: ticket, phase: 'installing', update_percentage: 39 }));
  assert.equal(installing.stage, 'installing');
  assert.equal(installing.admitted, true);
  assert.equal(reconcileFirmware(installing, read({ request_id: ticket, install_result: 10 })).stage, 'restarting');
  assert.equal(reconcileFirmware(installing, read({ request_id: null, boot_id: 0, installed_version: 'v1.5.0', latest_version: 'v1.6.0' })).stage, 'installed');
});

test('only an admitted update fails when a confirmed new boot still runs the old firmware', () => {
  const accepted = { ...attempt, admitted: true, stage: 'accepted' };
  const sameBoot = reconcileFirmware(accepted, read());
  assert.equal(sameBoot.stage, 'unconfirmed');
  assert.equal(sameBoot.admitted, true);
  assert.equal(reconcileFirmware(accepted, read({ boot_id: undefined })).stage, 'unconfirmed');
  assert.equal(reconcileFirmware(accepted, read({ boot_id: 0, boot_confirmed: false })).stage, 'unconfirmed');
  assert.equal(reconcileFirmware(accepted, read({ boot_id: 0, request_id: another })).stage, 'unconfirmed');
  assert.equal(reconcileFirmware(attempt, read({ boot_id: 0 })), attempt);
  assert.equal(reconcileFirmware(sameBoot, read({ boot_id: 0 })).stage, 'failed');

  const probation = reconcileFirmware(accepted, read({ boot_id: 0, installed_version: 'v1.5.0', boot_confirmed: false }));
  assert.equal(probation.stage, 'booted');
  assert.equal(reconcileFirmware(probation, read({ boot_id: 123 })).stage, 'failed');
  assert.equal(reconcileFirmware(probation, read({ boot_id: 0, installed_version: 'v1.5.0' })).stage, 'installed');
});

test('later install activity cannot reopen a failed attempt even if it carries the old LAN request ID', () => {
  const failed = reconcileFirmware(attempt, read({ request_id: ticket, install_result: 11 }));
  assert.equal(failed.stage, 'failed');
  assert.equal(reconcileFirmware(failed, read({ request_id: ticket, phase: 'installing' })), failed);
  assert.equal(reconcileFirmware(failed, read({ request_id: null, phase: 'installing' })), failed);
});

test('Bluetooth confirms the running target only from a new Info read for the same immutable ID', () => {
  const readback = { id: attempt.id, firmware: 'v1.5.0', infoReadAt: 245 };
  for (const changes of [{ id: undefined }, { id: '123456ABCDE0' }, { infoReadAt: 190 }, { firmware: 'v1.4.2' }]) {
    assert.equal(reconcileFirmwareFromBle(attempt, { ...readback, ...changes }), attempt);
  }
  const booted = reconcileFirmwareFromBle(attempt, readback);
  assert.equal(booted.stage, 'booted');
  assert.equal(booted.admitted, false);
});
