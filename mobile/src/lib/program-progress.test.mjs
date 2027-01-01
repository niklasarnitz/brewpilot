import assert from 'node:assert/strict';
import test from 'node:test';
import { machineCommands, programStates } from '@/ble/machine-settings';
import { decode } from '@/ble/protocol';
import { isBusy } from '@/lib/activities';
import {
  armRun, canArmWeight, closesAt, doneStep, endWeightLearning, followRun, isProgramShot, learnedDose, programFailure, programStep,
  programSteps, shotCorrection, startRun, supportsWeightLearning,
} from '@/lib/program-progress';

test('the page stays open only while the shot pours or saves', () => {
  assert.deepEqual([undefined, ...programStates].filter(isProgramShot), ['running', 'saving']);
});

test('program steps follow the session state and the scale phase', () => {
  const step = (state, phase) => programSteps[programStep(state, phase).step];
  assert.deepEqual(programStep('armed'), { step: 1, busy: false });
  assert.equal(step('running', 'taring'), 'Tare');
  assert.equal(step('running', 'running'), 'Shot');
  assert.equal(step('running'), 'Shot');
  // Saving still weighs the drip until the group releases the scale.
  assert.equal(step('saving', 'settling'), 'Measure drip');
  assert.equal(step('saving'), 'Measure drip');
  assert.equal(step('saving', 'idle'), 'Save');
  assert.deepEqual(programStep('saved'), { step: doneStep, busy: false });
  assert.deepEqual(programStep('idle'), { step: 0, busy: false });
});

test('a run keeps the target, last weight and step of the page’s own session', () => {
  const baseline = {};
  const follow = (run, ...states) => states.reduce((next, [state, phase, grams = null]) => followRun(next, { state, phase, grams }), run);
  let run = follow(startRun(), ['idle']);
  assert.equal(followRun(run, { state: 'idle', phase: 'idle', grams: 12 }), run);
  // The machine confirms Arm before or after it reports the session.
  for (const armed of [
    follow(armRun(run, 360, baseline), ['armed']),
    armRun(follow(run, ['armed']), 360, baseline),
  ]) {
    assert.deepEqual([armed.own, armed.target, armed.reached], [true, 360, -1]);
    run = follow(armed, ['armed'], ['running', 'taring', 0], ['running', 'running', 20.5], ['running', 'running'], ['saving', 'settling', 36.2], ['saving', 'idle', -180], ['saved', 'idle', 99]);
    assert.deepEqual([run.own, run.target, run.baseline, run.last, run.reached, run.result], [false, 360, baseline, 36.2, 4, true]);
  }
  const expired = follow(armRun(run, 360), ['armed'], ['failed']);
  assert.deepEqual([expired.own, expired.reached, expired.result], [false, -1, true]);
  // Armed again right after an earlier result, before the machine reports it.
  assert.equal(follow(armRun(expired, 200), ['failed'], ['armed']).target, 200);
});

const followStates = (run, ...states) => states.reduce((next, state) => followRun(next, { state, phase: 'idle', grams: null }), run);

test('a run forgets the target when Home Assistant arms, and an old result is not shown', () => {
  assert.equal(followStates(startRun('saved'), 'saved').result, false);
  assert.equal(followStates(startRun(), 'saved').result, false);
  const canceled = followStates(followStates(armRun(startRun('idle'), 360, {}), 'armed'), 'idle');
  const other = followStates(canceled, 'armed');
  assert.deepEqual([other.own, other.target, other.baseline], [false, undefined, undefined]);
  assert.equal(followStates(followStates(other, 'running'), 'saved').target, undefined);
});

test('the page’s Arm never claims a later session', () => {
  // The dose key was pressed before the page saw the machine armed.
  const quick = followStates(armRun(startRun('idle'), 360, {}), 'running');
  assert.deepEqual([quick.own, quick.target], [false, 360]);
  const later = followStates(quick, 'saved', 'armed');
  assert.deepEqual([later.own, later.target], [false, undefined]);
  // The reply was lost, and the machine never armed.
  const lost = armRun(startRun('idle'), 360, {}, true);
  const other = followStates(lost, 'idle', 'armed');
  assert.deepEqual([other.own, other.target], [false, undefined]);
  // It did arm, or its dose key was already pressed.
  const armed = followStates(lost, 'armed');
  assert.deepEqual([armed.own, armed.target], [true, 360]);
  assert.equal(followStates(armed, 'armed'), armed);
  assert.equal(followStates(armed, 'idle', 'armed').target, undefined);
  assert.equal(followStates(lost, 'running', 'saved').target, 360);
  // Still armed, but maybe for the target from before.
  assert.equal(followStates(armRun(armed, 200, {}, true), 'armed').target, undefined);
});

test('the valve closes early by a twentieth of the target, at most 2.0 g', () => {
  assert.equal(closesAt(420), 400);
  assert.equal(closesAt(360), 342);
  assert.equal(closesAt(1000), 980);
  assert.equal(closesAt(10), 10);
});

test('leaving disarms through the reconnected balance only for the owning machine', async () => {
  const machineId = '123456789ABC';
  const calls = [];
  await endWeightLearning(machineId, { machineId, balance: { end: async () => calls.push('reconnected') } });
  await endWeightLearning(machineId, { machineId: '223456789ABC', balance: { end: async () => calls.push('other machine') } });
  await endWeightLearning(undefined, { machineId: undefined, balance: { end: async () => calls.push('no ownership') } });
  assert.deepEqual(calls, ['reconnected']);
});

test('Timed failures distinguish an aborted shot from an unconfirmed save', () => {
  for (const timed of [true, false]) {
    assert.match(programFailure(3, timed), /cup was lifted, the weight exceeded the target by more than 10 g/);
  }
  assert.match(programFailure(3, true), /keeps its previous amount/);
  assert.doesNotMatch(programFailure(3, true), /settle|flow was measured/);
  assert.match(programFailure(3, false), /no flow was measured/);
  assert.match(programFailure(4, true), /Check Doses\.$/);
  assert.doesNotMatch(programFailure(4, true), /keeps its previous amount/);
});

test('Timed learning can arm without meters, but needs live writable Bluetooth and Settings', () => {
  assert.equal(supportsWeightLearning(2, true, true), true);
  assert.equal(supportsWeightLearning(2, false, true), false);
  assert.equal(supportsWeightLearning(2, true, false), false);
  assert.equal(supportsWeightLearning(0, true, true), true);
  assert.equal(supportsWeightLearning(1, true, true), false);

  const frame = Buffer.alloc(20);
  frame.set([2, 0, 7, 7, 0, 0, 0, 1]);
  const session = { snapshot: decode(frame) };
  assert.equal(session.snapshot.meters, false);
  const opened = { link: 3, programState: 'idle' };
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

test('the result names the key whose target or weighed record changed, from full 32-bit Settings', async () => {
  // Settings without a scale: targets at 6 + 4i, names at 22, weighed records at 48 + 10i.
  const reply = Buffer.alloc(88);
  reply[4] = 2;
  reply.writeUInt32LE(10_000, 27);
  reply.writeUInt32LE(5, 35);
  reply.writeUInt32LE(12_340, 14);
  const commands = machineCommands(async (op, payload) => {
    assert.equal(op, 1);
    assert.equal(payload.length, 0);
    return Uint8Array.from(reply);
  });
  const weigh = (key, amount, tenths, flow) => {
    reply.writeUInt32LE(amount, 48 + 10 * key);
    reply.writeUInt16LE(tenths, 52 + 10 * key);
    reply.writeUInt32LE(flow, 54 + 10 * key);
  };
  const timed = await commands.settings();
  reply.writeUInt32LE(70_031, 14);
  weigh(2, 70_031, 420, 600);
  assert.deepEqual(learnedDose(timed, await commands.settings()), {
    button: 2, title: 'Right single saved for 42.0 g', change: '70.031 s (before: 12.34)',
    mode: 2, weighed: { amount: 70_031, tenths: 420, flow: 600 },
  });
  assert.equal(learnedDose(await commands.settings(), await commands.settings()), undefined);

  // Volumetric with a custom name for the first key, which shifts the weighed records by 3 bytes.
  reply.fill(0, 6, 22);
  reply.fill(0, 48);
  reply[4] = 0;
  const named = Buffer.concat([reply.subarray(0, 22), Buffer.from([3, 0x41, 0x42, 0x43]), reply.subarray(23)]);
  const volumetric = machineCommands(async () => Uint8Array.from(named));
  const before = await volumetric.settings();
  named.writeUInt32LE(2497, 6);
  named.writeUInt32LE(2497, 51);
  named.writeUInt16LE(420, 55);
  named.writeUInt32LE(16_000, 57);
  assert.deepEqual(learnedDose(before, await volumetric.settings()), {
    button: 0, title: 'ABC saved for 42.0 g', change: '2497 pulses',
    mode: 0, weighed: { amount: 2497, tenths: 420, flow: 16_000 },
  });
  // The same amount saved again still names the key through its weighed record.
  const again = await volumetric.settings();
  named.writeUInt16LE(421, 55);
  assert.deepEqual(learnedDose(again, await volumetric.settings()), {
    button: 0, title: 'ABC saved for 42.1 g', change: '2497 pulses (before: 2497)',
    mode: 0, weighed: { amount: 2497, tenths: 421, flow: 16_000 },
  });
  for (const [mode, state] of [[0, 1], [0, 2], [2, 0]]) {
    named.set([mode, state], 4);
    assert.equal(learnedDose(before, await volumetric.settings()), undefined);
  }
});

test('the correction compares the saved dose with what the shot itself used', () => {
  // 1.8 g over at 0.016 g per pulse.
  const pulses = { mode: 0, weighed: { amount: 2497, tenths: 420, flow: 16_000 } };
  assert.equal(shotCorrection(pulses, 438),
    'This shot ended at 43.8 g after 2610 pulses. The saved dose is 113 pulses less.');
  assert.equal(shotCorrection(pulses, 410),
    'This shot ended at 41.0 g after 2435 pulses. The saved dose is 62 pulses more.');
  assert.equal(shotCorrection({ mode: 0, weighed: { amount: 50, tenths: 420, flow: 1_000_000 } }, 430),
    'This shot ended at 43.0 g after 51 pulses. The saved dose is 1 pulse less.');
  assert.equal(shotCorrection({ mode: 2, weighed: { amount: 28_000, tenths: 420, flow: 1500 } }, 438),
    'This shot ended at 43.8 g after 29.2 s. The saved dose is 1.2 s less.');
  // Without a measured flow or a difference there is nothing to compare.
  assert.equal(shotCorrection({ mode: 0, weighed: { amount: 0, tenths: 0, flow: 0 } }, 438), undefined);
  assert.equal(shotCorrection(pulses, 420), undefined);
});
