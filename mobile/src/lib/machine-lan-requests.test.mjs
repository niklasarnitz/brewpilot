import assert from 'node:assert/strict';
import test from 'node:test';
import { decode } from '../ble/protocol.ts';
import { machineCommands, machineLanRequests, UncertainMachineWrite } from './machine-commands.ts';

const bytes = (...values) => Uint8Array.of(...values);
const hello = (token) => bytes(2, 0, token, 0, 0, 0, 0, 0, 0, 0, 0);
const reply = (frame, result) => bytes(...frame.slice(0, 10), result);

test('reconnecting at a new address waits for old HTTPS I/O before status, session and commands', async () => {
  const open = machineLanRequests();
  const oldLink = new AbortController();
  const startedWrite = Promise.withResolvers();
  const finishWrite = Promise.withResolvers();
  const startedPoll = Promise.withResolvers();
  const finishPoll = Promise.withResolvers();
  const calls = [];
  const status = bytes(2, 10, 0, 1, 0, 0, 255, 2, 0x34, 0x12, 0, 0, 0, 0, 0, 0, 0x87, 0x65, 0x43, 0x02);
  const old = open('000000000001', oldLink.signal, async (route, frame) => {
    calls.push(`old ${route}`);
    if (route === 'session') return hello(1);
    assert.equal(route, 'command');
    startedWrite.resolve();
    await finishWrite.promise;
    return reply(frame, 0);
  });
  const write = await old.commands();
  const abandonedWrite = assert.rejects(write(9, bytes(2, 65)), /connection ended/);
  await startedWrite.promise;
  const abandonedPoll = assert.rejects(old.status(), /connection ended/);
  oldLink.abort();

  const live = new AbortController().signal;
  const replacement = open('000000000001', live, async (route, frame) => {
    calls.push(`new ${route}`);
    if (route === 'session') return hello(2);
    if (route === 'command') {
      assert.equal(frame[1], 1);
      assert.equal(frame[2], 2);
      return reply(frame, 0);
    }
    startedPoll.resolve();
    await finishPoll.promise;
    return status;
  });
  const poll = replacement.status();
  const commands = replacement.commands();
  const anotherMachine = open('000000000002', live, async (route) => {
    calls.push(`other ${route}`);
    return bytes(21);
  });
  assert.deepEqual(await anotherMachine.status(), bytes(21));
  assert.deepEqual(calls, ['old session', 'old command', 'other status']);

  finishWrite.resolve();
  await startedPoll.promise;
  assert.deepEqual(calls.slice(3), ['new status']);
  finishPoll.resolve();
  const dashboard = decode(await poll);
  assert.equal(dashboard.uptime, 0x02436587);
  assert.equal(dashboard.groups[0].pulses, 0x1234);
  assert.equal(dashboard.groups[1].cycle, 255);
  const read = await commands;
  assert.deepEqual(await read(1, bytes()), bytes());
  await Promise.all([abandonedWrite, abandonedPoll]);
  assert.deepEqual(calls.slice(3), ['new status', 'new session', 'new command']);
});

test('503 leaves a write uncertain without a LAN or BLE replay', async () => {
  const open = machineLanRequests();
  const lan = [];
  const ble = [];
  const router = machineCommands('A');
  const link = open('A', new AbortController().signal, async (route) => {
    lan.push(route);
    if (route === 'session') return hello(1);
    throw new Error('HTTP 503');
  });
  router.attach('lan', 'A', { request: await link.commands(), failed: () => {} });
  router.attach('ble', 'A', { request: async (op) => { ble.push(op); return bytes(11); }, failed: () => {} });
  await assert.rejects(router.request(9, bytes(2, 65)), UncertainMachineWrite);
  assert.deepEqual(lan, ['session', 'command']);
  assert.deepEqual(ble, []);
  assert.deepEqual(await router.request(1, bytes()), bytes(11));
  assert.deepEqual(ble, [1]);
});

test('a lost firmware POST holds the HTTPS queue through reconnect, then only GET runs', async () => {
  const open = machineLanRequests();
  const previous = new AbortController();
  const installStarted = Promise.withResolvers();
  const loseReply = Promise.withResolvers();
  const calls = [];
  const ticket = new TextEncoder().encode('0123456789abcdef'.repeat(2));
  const old = open('machine', previous.signal, async (route, body) => {
    calls.push(`old ${route}`);
    assert.deepEqual(body, ticket);
    installStarted.resolve();
    await loseReply.promise;
    throw new Error('Socket closed before 202');
  });
  const offered = ticket.slice();
  const lost = assert.rejects(old.installFirmware(offered), /Socket closed before 202/);
  offered.fill(0);
  await installStarted.promise;
  const abandoned = assert.rejects(old.firmware(), /connection ended/);
  previous.abort();
  const next = open('machine', new AbortController().signal, async (route, frame) => {
    calls.push(`new ${route}`);
    if (route === 'session') return hello(2);
    if (route === 'command') return reply(frame, 0);
    assert.equal(frame.length, 0);
    return bytes(route === 'firmware' ? 31 : 41);
  });
  const read = next.firmware();
  const status = next.status();
  const commands = next.commands();
  await Promise.resolve();
  assert.deepEqual(calls, ['old firmwareInstall']);
  loseReply.resolve();
  assert.deepEqual(await read, bytes(31));
  assert.deepEqual(await status, bytes(41));
  assert.deepEqual(await (await commands)(1, bytes()), bytes());
  await Promise.all([lost, abandoned]);
  assert.deepEqual(calls, ['old firmwareInstall', 'new firmware', 'new status', 'new session', 'new command']);
});

test('manual Wi-Fi discovery sends one empty check request without a command session or install', async () => {
  const calls = [];
  const link = machineLanRequests()('machine', new AbortController().signal, async (route, body) => {
    calls.push([route, body]);
    if (route === 'firmware/check') throw new Error('Check reply lost');
    return bytes(31);
  });
  await assert.rejects(link.checkFirmware(), /Check reply lost/);
  assert.deepEqual(await link.firmware(), bytes(31));
  assert.deepEqual(calls, [['firmware/check', bytes()], ['firmware', bytes()]]);
});
