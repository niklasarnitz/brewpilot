import test from 'node:test';
import assert from 'node:assert/strict';
import { machineCommands } from '../ble/machine-settings.ts';
import { capabilities, decode, decodeScale, scale } from '../ble/protocol.ts';
import { isBusy } from './activities.ts';
import {
  canArmWeight, doneStep, endWeightLearning, learnedDose, learnedDuration, programFailure, programStep, programSteps,
  supportsWeightLearning, timedTargets, weightBar,
} from './program-progress.ts';

test('program steps follow the session state and the scale phase', () => {
  const step = (state, phase) => programSteps[programStep(state, phase).step];
  assert.equal(step('open'), 'Arm');
  assert.deepEqual(programStep('armed'), { step: 1, busy: false });
  assert.equal(step('running', 'taring'), 'Tare');
  assert.equal(step('running', 'running'), 'Pour');
  assert.equal(step('running'), 'Pour');
  // Saving still weighs the drip until the group releases the scale.
  assert.equal(step('saving', 'settling'), 'Measure drip');
  assert.equal(step('saving'), 'Measure drip');
  assert.equal(step('saving', 'idle'), 'Save');
  assert.deepEqual(programStep('saved'), { step: doneStep, busy: false });
  assert.deepEqual(programStep('idle'), { step: 0, busy: true });
});

test('the weight bar fills to the target and shows the drip past it', () => {
  assert.deepEqual(weightBar(null, 360), { fill: 0, drip: 0, target: 1 / 1.15 });
  assert.deepEqual(weightBar(-12, 360), { fill: 0, drip: 0, target: 1 / 1.15 });
  const pouring = weightBar(180, 360);
  assert.ok(Math.abs(pouring.fill - 180 / 414) < 1e-12);
  assert.equal(pouring.drip, 0);
  // Far past the target the bar rescales so that fill and drip stay within its width.
  const over = weightBar(500, 360);
  assert.equal(over.fill + over.drip, 1);
  assert.equal(over.target, 360 / 500);
});

test('the learned dose is the key whose count changed', () => {
  assert.deepEqual(learnedDose([10, 20, 30, 40], [10, 24, 30, 40]), { key: 1, before: 20, after: 24 });
  assert.equal(learnedDose([10, 20, 30, 40], [10, 20, 30, 40]), undefined);
});

test('leaving ends programming through the reconnected balance only for the owning request', async () => {
  const request = async () => new Uint8Array();
  const calls = [];
  await endWeightLearning(request, { request, balance: { end: async () => calls.push('reconnected') } });
  await endWeightLearning(request, { request: async () => new Uint8Array(), balance: { end: async () => calls.push('other machine') } });
  await endWeightLearning(undefined, { request, balance: { end: async () => calls.push('no ownership') } });
  assert.deepEqual(calls, ['reconnected']);
});

test('Timed failures distinguish an aborted shot from an unconfirmed save', () => {
  assert.match(programFailure(3, true), /cup was lifted, more than 5 g/);
  assert.match(programFailure(3, true), /keeps its previous amount/);
  assert.doesNotMatch(programFailure(3, true), /settle|flow was measured/);
  assert.match(programFailure(3, false), /no flow was measured/);
  assert.match(programFailure(4, true), /Check Dose settings/);
  assert.doesNotMatch(programFailure(4, true), /keeps its previous amount/);
});

test('Timed learning can arm without meters, but needs live writable Bluetooth and Settings', () => {
  const characteristic = { uuid: scale, isReadable: true, isWritableWithResponse: true, isNotifiable: true };
  const { program } = capabilities([characteristic], 4);
  assert.equal(supportsWeightLearning(2, program, true), true);
  assert.equal(supportsWeightLearning(2, capabilities([], 4).program, true), false);
  assert.equal(supportsWeightLearning(2, capabilities([{ ...characteristic, isNotifiable: false }], 4).program, true), false);
  assert.equal(supportsWeightLearning(2, program, false), false);
  assert.equal(supportsWeightLearning(0, program, false), true);
  assert.equal(supportsWeightLearning(0, capabilities([characteristic], 3).program, false), false);
  assert.equal(supportsWeightLearning(0, capabilities([{ ...characteristic, isWritableWithResponse: false }], 4).program, false), false);
  assert.equal(supportsWeightLearning(1, program, true), false);

  const frame = Buffer.alloc(20);
  frame.set([2, 0, 7, 7, 0, 0, 0, 1]);
  const session = { snapshot: decode(frame) };
  assert.equal(session.snapshot.meters, false);
  const opened = decodeScale(Uint8Array.of(2, 1, 0, 2, 3, 1, ...new Uint8Array(14)));
  assert.equal(canArmWeight(opened, isBusy(session)), true);
  assert.equal(canArmWeight({ ...opened, programState: 'armed' }, isBusy(session)), true);
  assert.equal(canArmWeight({ ...opened, programState: 'running' }, isBusy(session)), false);
  assert.equal(canArmWeight({ ...opened, link: 4 }, isBusy(session)), false);
  assert.equal(canArmWeight({ ...opened, monitorLost: true }, isBusy(session)), false);
  for (const busy of [
    {}, { ...session, reconnecting: true }, { ...session, updating: {} },
    { snapshot: decode(frame.with(1, 2)) }, // pump
    { snapshot: decode(frame.with(1, 4)) }, // tea
    { snapshot: decode(frame.with(4, 1)) }, // keypad programming
  ]) assert.equal(canArmWeight(opened, isBusy(busy)), false);
});

test('Timed result uses full 32-bit Settings durations, not legacy pulse or scale targets', async () => {
  const reply = Buffer.alloc(48);
  reply[4] = 2;
  reply.writeUInt32LE(10000, 27);
  reply.writeUInt32LE(5, 35);
  reply.writeUInt32LE(12345, 14);
  const commands = machineCommands(async (op, payload) => {
    assert.equal(op, 1);
    assert.equal(payload.length, 0);
    return Uint8Array.from(reply);
  });
  const before = timedTargets(await commands.settings());
  reply.writeUInt32LE(70031, 14);
  assert.deepEqual(learnedDuration(before, await commands.settings()), { key: 2, change: '12345 ms → 70031 ms' });
  assert.equal(learnedDuration(timedTargets(await commands.settings()), await commands.settings()), undefined);
  for (const [mode, state] of [[2, 1], [2, 2], [0, 0], [1, 0]]) {
    reply.set([mode, state], 4);
    const settings = await commands.settings();
    assert.throws(() => timedTargets(settings), /Timed dose settings are unavailable/);
    assert.throws(() => learnedDuration(before, settings), /Timed dose settings are unavailable/);
  }
});
