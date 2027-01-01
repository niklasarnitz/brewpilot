import { test } from 'vitest';
import { machineCommands, programStates } from '@/ble/machine-settings';
import { decode } from '@/ble/protocol';
import type { Session } from '@/context/machine';
import { isBusy } from '@/lib/activities';
import { createCommandRouter, op } from '@/lib/machine-commands';
import {
  armRun, canArmWeight, closesAt, doneStep, followRun, isProgramShot, learnedDose, pendingDisarms, programFailure, type ProgramRun,
  programStep, programSteps, shotCorrection, startRun, supportsWeightLearning,
} from '@/lib/program-progress';
import { assert } from '@/test/assert';

type Baseline = NonNullable<ProgramRun['baseline']>;
type ProgramState = (typeof programStates)[number];
type Phase = Parameters<typeof programStep>[1];
type Reading = [state: ProgramState, phase?: Phase, grams?: number];
const asSession = (part: Partial<Session>) => part as Session;
const asBaseline = (part: Partial<Baseline>) => part as Baseline;

test('the page stays open only while the shot pours or saves', () => {
  assert.deepStrictEqual([undefined, ...programStates].filter(isProgramShot), ['running', 'saving']);
});

test('program steps follow the session state and the scale phase', () => {
  const step = (state: ProgramState, phase?: Phase) => programSteps[programStep(state, phase).step];
  assert.deepStrictEqual(programStep('armed', undefined), { step: 1, busy: false });
  assert.strictEqual(step('running', 'taring'), 'Tare');
  assert.strictEqual(step('running', 'running'), 'Shot');
  assert.strictEqual(step('running'), 'Shot');
  // Saving still weighs the drip until the group releases the scale.
  assert.strictEqual(step('saving', 'settling'), 'Measure drip');
  assert.strictEqual(step('saving'), 'Measure drip');
  assert.strictEqual(step('saving', 'idle'), 'Save');
  assert.deepStrictEqual(programStep('saved', undefined), { step: doneStep, busy: false });
  assert.deepStrictEqual(programStep('idle', undefined), { step: 0, busy: false });
});

test('a run keeps the target, last weight and step of the page’s own session', () => {
  const baseline = asBaseline({});
  const follow = (run: ProgramRun, ...states: Reading[]) => states.reduce((next, [state, phase, grams = null]) => followRun(next, { state, own: state !== 'idle', phase, grams }), run);
  let run = follow(startRun(), ['idle']);
  assert.strictEqual(followRun(run, { state: 'idle', own: false, phase: 'idle', grams: 12 }), run);
  // The machine confirms Arm before or after it reports the session.
  for (const armed of [
    follow(armRun(run, 360, baseline), ['armed']),
    armRun(follow(run, ['armed']), 360, baseline),
  ]) {
    assert.deepStrictEqual([armed.own, armed.target, armed.reached], [true, 360, -1]);
    run = follow(armed, ['armed'], ['running', 'taring', 0], ['running', 'running', 20.5], ['running', 'running'], ['saving', 'settling', 36.2], ['saving', 'idle', -180], ['saved', 'idle', 99]);
    assert.deepStrictEqual([run.own, run.target, run.baseline, run.last, run.reached, run.result], [false, 360, baseline, 36.2, 4, true]);
  }
  const expired = follow(armRun(run, 360), ['armed'], ['failed']);
  assert.deepStrictEqual([expired.own, expired.reached, expired.result], [false, -1, true]);
  // Armed again right after an earlier result, before the machine reports it.
  assert.strictEqual(follow(armRun(expired, 200), ['failed'], ['armed']).target, 200);
});

const followStates = (own: boolean) => (run: ProgramRun, ...states: ProgramState[]) =>
  states.reduce((next, state) => followRun(next, { state, own, phase: 'idle', grams: null }), run);
// Sessions this page armed, and those from Home Assistant or another phone.
const here = followStates(true);
const elsewhere = followStates(false);
const idleRun = startRun({ state: 'idle', own: false });

test('a run forgets the target when Home Assistant arms, and an old result is not shown', () => {
  assert.strictEqual(elsewhere(startRun({ state: 'saved', own: false }), 'saved').result, false);
  assert.strictEqual(elsewhere(startRun(), 'saved').result, false);
  const canceled = here(armRun(idleRun, 360, asBaseline({})), 'armed', 'idle');
  const other = elsewhere(canceled, 'armed');
  assert.deepStrictEqual([other.own, other.target, other.baseline], [false, undefined, undefined]);
  const saved = elsewhere(other, 'running', 'saved');
  assert.deepStrictEqual([saved.target, saved.result], [undefined, true]);
});

test('a session that replaced the page’s own one while the app was disconnected is not the page’s', () => {
  const armed = here(armRun(idleRun, 360, asBaseline({})), 'armed');
  // Whatever the machine reports first after the reconnect.
  for (const state of ['armed', 'running', 'saved'] as const) {
    const other = elsewhere(armed, state);
    assert.deepStrictEqual([other.own, other.target, other.baseline, other.result], [false, undefined, undefined, state === 'saved']);
  }
  // Also if the page never saw its own session, or its shot already ran.
  assert.strictEqual(elsewhere(armRun(idleRun, 360, asBaseline({})), 'running').target, undefined);
  assert.strictEqual(elsewhere(here(armed, 'running'), 'running').target, undefined);
  assert.strictEqual(elsewhere(armRun(idleRun, 360, asBaseline({}), true), 'armed').target, undefined);
  // The page can take a session over, before or after the machine reports it.
  const theirs = elsewhere(idleRun, 'armed');
  const taken = here(elsewhere(armRun(theirs, 200, asBaseline({})), 'armed'), 'armed');
  assert.deepStrictEqual([taken.own, taken.target], [true, 200]);
  // Its lost Arm never replaced theirs.
  const lost = elsewhere(armRun(theirs, 200, asBaseline({}), true), 'armed');
  assert.deepStrictEqual([lost.own, lost.target], [false, undefined]);
});

test('the page’s Arm never claims a later session', () => {
  // The dose key was pressed before the page saw the machine armed.
  const quick = here(armRun(idleRun, 360, asBaseline({})), 'running');
  assert.deepStrictEqual([quick.own, quick.target], [false, 360]);
  const later = elsewhere(here(quick, 'saved'), 'armed');
  assert.deepStrictEqual([later.own, later.target], [false, undefined]);
  // The reply was lost, and the machine never armed.
  const lost = armRun(idleRun, 360, asBaseline({}), true);
  const other = elsewhere(lost, 'idle', 'armed');
  assert.deepStrictEqual([other.own, other.target], [false, undefined]);
  // It did arm, or its dose key was already pressed.
  const armed = here(lost, 'armed');
  assert.deepStrictEqual([armed.own, armed.target], [true, 360]);
  assert.strictEqual(here(armed, 'armed'), armed);
  assert.strictEqual(here(lost, 'running', 'saved').target, 360);
  // Still armed, but maybe for the target from before.
  assert.strictEqual(here(armRun(armed, 200, asBaseline({}), true), 'armed').target, undefined);
});

test('the valve closes early by a twentieth of the target, at most 2.0 g', () => {
  assert.strictEqual(closesAt(420), 400);
  assert.strictEqual(closesAt(360), 342);
  assert.strictEqual(closesAt(1000), 980);
  assert.strictEqual(closesAt(10), 10);
});

test('leaving offline disarms once on the same machine after a fresh matching reading', async () => {
  const disarms = pendingDisarms();
  const router = createCommandRouter('A');
  const send: Session['request'] = (operation, bytes) => router.request(operation, bytes);
  const armed = { programOwner: 7, programState: 'armed' } as const;
  const calls: number[][] = [];
  await disarms.end('A', 7, send);
  router.attach('A', {
    request: async (operation, bytes) => { calls.push([operation, ...bytes]); return new Uint8Array(); },
    failed: () => assert.fail('unexpected disconnect'),
  });
  await disarms.reconcile('B', armed, send);
  assert.deepStrictEqual(calls, []);
  await Promise.all([disarms.reconcile('A', armed, send), disarms.reconcile('A', armed, send)]);
  await disarms.reconcile('A', armed, send);
  assert.deepStrictEqual(calls, [[op.teach, 3, 0, 0, 7, 0, 0, 0]]);
});

const lostReply = async () => { throw new Error('reply lost'); };

test('an unconfirmed disarm never follows a replacement session or a running shot', async () => {
  const disarms = pendingDisarms();
  const armed = { programOwner: 7, programState: 'armed' } as const;
  const calls: number[] = [];
  const send = async (operation: number) => { calls.push(operation); return new Uint8Array(); };
  for (const reading of [{ ...armed, programOwner: 0 }, { ...armed, programOwner: 8 },
    { ...armed, programState: 'running' }, { ...armed, programState: 'idle' }] as const) {
    await disarms.end('A', 7, lostReply);
    await disarms.reconcile('A', reading, send);
    await disarms.reconcile('A', armed, send);
  }
  await disarms.end('A', 7, lostReply);
  disarms.rearm('A', 7);
  await disarms.reconcile('A', armed, send);
  assert.deepStrictEqual(calls, []);
});

test('Timed failures distinguish an aborted shot from an unconfirmed save', () => {
  for (const timed of [true, false]) {
    assert.match(programFailure(3, timed), /cup was lifted, the weight exceeded the target by more than 10 g/);
  }
  assert.match(programFailure(3, true), /keeps its previous amount/);
  assert.notMatch(programFailure(3, true), /settle|flow was measured/);
  assert.match(programFailure(3, false), /no flow was measured/);
  assert.match(programFailure(4, true), /Check Doses\.$/);
  assert.notMatch(programFailure(4, true), /keeps its previous amount/);
});

test('Timed learning can arm without meters, but needs live writable Bluetooth and Settings', () => {
  assert.strictEqual(supportsWeightLearning(2, true, true), true);
  assert.strictEqual(supportsWeightLearning(2, false, true), false);
  assert.strictEqual(supportsWeightLearning(2, true, false), false);
  assert.strictEqual(supportsWeightLearning(0, true, true), true);
  assert.strictEqual(supportsWeightLearning(1, true, true), false);

  const frame = Buffer.alloc(20);
  frame.set([2, 0, 7, 7, 0, 0, 0, 1]);
  const session = { snapshot: decode(frame) };
  assert.strictEqual(session.snapshot.meters, false);
  const opened = { link: 3, programState: 'idle' as const };
  assert.strictEqual(canArmWeight(opened, isBusy(asSession(session))), true);
  assert.strictEqual(canArmWeight({ ...opened, programState: 'armed' }, isBusy(asSession(session))), true);
  assert.strictEqual(canArmWeight({ ...opened, programState: 'running' }, isBusy(asSession(session))), false);
  assert.strictEqual(canArmWeight({ ...opened, link: 4 }, isBusy(asSession(session))), false);
  assert.strictEqual(canArmWeight({ ...opened, monitorLost: true }, isBusy(asSession(session))), false);
  const busies: Partial<Session>[] = [
    {}, { ...session, reconnecting: true }, { ...session, updating: { phase: 'download', version: '1.0.0' } },
    { snapshot: decode(frame.with(1, 2)) }, // pump
    { snapshot: decode(frame.with(1, 4)) }, // tea
    { snapshot: decode(frame.with(4, 1)) }, // keypad programming
  ];
  for (const busy of busies) assert.strictEqual(canArmWeight(opened, isBusy(asSession(busy))), false);
});

test('the result names the key whose target or weighed record changed, from full 32-bit Settings', async () => {
  // Settings without a scale: targets at 6 + 4i, names at 22, weighed records at 48 + 10i.
  const reply = Buffer.alloc(88);
  reply[4] = 2;
  reply.writeUInt32LE(10_000, 27);
  reply.writeUInt32LE(5, 35);
  reply.writeUInt32LE(12_340, 14);
  const commands = machineCommands(async (op, payload) => {
    assert.strictEqual(op, 1);
    assert.strictEqual(payload.length, 0);
    return Uint8Array.from(reply);
  });
  const weigh = (key: number, amount: number, tenths: number, flow: number) => {
    reply.writeUInt32LE(amount, 48 + 10 * key);
    reply.writeUInt16LE(tenths, 52 + 10 * key);
    reply.writeUInt32LE(flow, 54 + 10 * key);
  };
  const timed = await commands.settings();
  reply.writeUInt32LE(70_031, 14);
  weigh(2, 70_031, 420, 600);
  assert.deepStrictEqual(learnedDose(timed, await commands.settings()), {
    button: 2, title: 'Right single saved for 42.0 g', change: '70.031 s (before: 12.34)',
    mode: 2, weighed: { amount: 70_031, tenths: 420, flow: 600 },
  });
  assert.strictEqual(learnedDose(await commands.settings(), await commands.settings()), undefined);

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
  assert.deepStrictEqual(learnedDose(before, await volumetric.settings()), {
    button: 0, title: 'ABC saved for 42.0 g', change: '2497 pulses',
    mode: 0, weighed: { amount: 2497, tenths: 420, flow: 16_000 },
  });
  // The same amount saved again still names the key through its weighed record.
  const again = await volumetric.settings();
  named.writeUInt16LE(421, 55);
  assert.deepStrictEqual(learnedDose(again, await volumetric.settings()), {
    button: 0, title: 'ABC saved for 42.1 g', change: '2497 pulses (before: 2497)',
    mode: 0, weighed: { amount: 2497, tenths: 421, flow: 16_000 },
  });
  for (const [mode, state] of [[0, 1], [0, 2], [2, 0]]) {
    named.set([mode, state], 4);
    assert.strictEqual(learnedDose(before, await volumetric.settings()), undefined);
  }
});

test('the correction compares the saved dose with what the shot itself used', () => {
  // 1.8 g over at 0.016 g per pulse.
  const pulses = { mode: 0, weighed: { amount: 2497, tenths: 420, flow: 16_000 } };
  assert.strictEqual(shotCorrection(pulses, 438),
    'This shot ended at 43.8 g after 2610 pulses. The saved dose is 113 pulses less.');
  assert.strictEqual(shotCorrection(pulses, 410),
    'This shot ended at 41.0 g after 2435 pulses. The saved dose is 62 pulses more.');
  assert.strictEqual(shotCorrection({ mode: 0, weighed: { amount: 50, tenths: 420, flow: 1_000_000 } }, 430),
    'This shot ended at 43.0 g after 51 pulses. The saved dose is 1 pulse less.');
  assert.strictEqual(shotCorrection({ mode: 2, weighed: { amount: 28_000, tenths: 420, flow: 1500 } }, 438),
    'This shot ended at 43.8 g after 29.2 s. The saved dose is 1.2 s less.');
  // Without a measured flow or a difference there is nothing to compare.
  assert.strictEqual(shotCorrection({ mode: 0, weighed: { amount: 0, tenths: 0, flow: 0 } }, 438), undefined);
  assert.strictEqual(shotCorrection(pulses, 420), undefined);
});
