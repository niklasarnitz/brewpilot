import test from 'node:test';
import assert from 'node:assert/strict';
import { buttons } from '../ble/protocol.ts';
import { shotRecorder } from './shot-recorder.ts';
import { mergeShots } from './shots.ts';

const t0 = 1_800_000_000_000;
const idle = { extracting: false, cycle: 0, button: 'None', pulses: 0, target: 0 };
const pour = (button, pulses = 0, target = 0) => ({ extracting: true, cycle: 0, button, pulses, target });
const frame = (first, second = idle, rest = {}) => ({
  uptime: 100, programming: 'Off', groups: [first, second], ...rest,
});
const scale = (grams, mode = 0) => ({ mode, targets: [180, 360, 240, 480], grams });

test('recorder: a shot is followed from the first frame to its end with its weight curve', () => {
  const recorder = shotRecorder(buttons);
  assert.equal(recorder.status(frame(idle), t0 - 1000, 0, null).live, undefined);
  assert.equal(recorder.sample(scale(0.2, 1), t0 - 500), undefined);

  const started = recorder.status(frame(idle, pour('Left double', 0, 120)), t0, 0, null);
  assert.deepEqual(started.finished, []);
  assert.deepEqual(started.live, [
    { group: 2, button: 1, start: t0, pulses: 0, target: 120, grams: 0.2, programming: false, curve: [] },
  ]);
  // The same frame again is no change.
  assert.equal(recorder.status(frame(idle, pour('Left double', 0, 120)), t0 + 100, 0, null).live, undefined);

  assert.deepEqual(recorder.sample(scale(1.5, 1), t0 + 250)[0].curve, [{ t: 250, grams: 1.5, pulses: 0 }]);
  assert.equal(recorder.status(frame(idle, pour('Left double', 40, 120)), t0 + 1000, 0, null).live[0].pulses, 40);
  const weighed = recorder.sample(scale(36.4, 1), t0 + 27_750);
  assert.equal(weighed[0].grams, 36.4);

  const ended = recorder.status(frame(idle, idle, { uptime: 128 }), t0 + 28_000, 0, 7);
  assert.deepEqual(ended.live, []);
  assert.deepEqual(ended.finished, [
    {
      key: `live-2-${t0}`, boot: 7, seq: null, uptime: 128, time: t0 + 28_000, group: 2, button: 1,
      outcome: null, byWeight: true, programming: false, duration: 280, pulses: 40, targetPulses: 120,
      targetWeight: 360, weight: 364, correction: 0,
      curve: [
        { t: 250, grams: 1.5, pulses: 0 },
        { t: 27_750, grams: 36.4, pulses: 40 },
      ],
    },
  ]);
  // Nothing is left running.
  assert.equal(recorder.sample(scale(36.6, 1), t0 + 28_250), undefined);
});

test('recorder: without a scale the shot has no weight or curve; under 5 s it is not kept', () => {
  const recorder = shotRecorder(buttons);
  recorder.status(frame(pour('Continuous', 0, 0), idle, { programming: 'Group 1' }), t0, 0, 3);
  recorder.sample(scale(null), t0 + 250);
  const [shot] = recorder.status(frame(idle), t0 + 5000, 0, 3).finished;
  assert.equal(shot.weight, null);
  assert.equal(shot.curve, undefined);
  assert.equal(shot.byWeight, false);
  assert.equal(shot.targetWeight, 0);
  assert.equal(shot.programming, true);
  assert.equal(shot.duration, 50);

  recorder.status(frame(pour('Left single')), t0 + 10_000, 0, 3);
  assert.deepEqual(recorder.status(frame(idle), t0 + 14_900, 0, 3), { live: [], finished: [] });
});

test('recorder: two groups starting in the same frame are two shots', () => {
  const recorder = shotRecorder(buttons);
  const { live } = recorder.status(frame(pour('Left single', 0, 60), pour('Right double', 0, 130)), t0, 0, 4);
  assert.deepEqual(live.map((shot) => shot.group), [1, 2]);
  assert.deepEqual(live.map((shot) => shot.target), [60, 130]);
  recorder.sample(scale(20), t0 + 9000);
  // Group 1 stops first; group 2 keeps running under its own identity.
  const first = recorder.status(frame(idle, pour('Right double', 90, 130), { uptime: 110 }), t0 + 10_000, 0, 4);
  assert.deepEqual(first.live.map((shot) => shot.group), [2]);
  recorder.sample(scale(23), t0 + 11_000);
  const second = recorder.status(frame(idle, idle, { uptime: 112 }), t0 + 12_000, 0, 4);
  const shots = [...first.finished, ...second.finished];
  assert.ok(shots.every((shot) => shot.curve === undefined && shot.weight === null));
  assert.deepEqual(shots.map((shot) => [shot.group, shot.button, shot.duration]), [[1, 0, 100], [2, 3, 120]]);
  assert.notEqual(shots[0].key, shots[1].key);
  assert.equal(mergeShots([], shots).length, 2);
});

test('recorder: only the running scale owner receives the M29 weight curve', () => {
  const recorder = shotRecorder(buttons);
  const sample = (phase, grams) => ({ ...scale(grams), owner: 2, phase });
  recorder.sample(sample('taring', 120), t0 - 500);
  const both = frame(pour('Continuous'), pour('Left single'));
  const { live } = recorder.status(both, t0, 0, 2);
  assert.deepEqual(live.map((shot) => shot.grams), [null, null]);
  recorder.sample(sample('taring', 100), t0 + 10);
  const running = recorder.sample(sample('running', 18), t0 + 6000);
  assert.deepEqual(running.map((shot) => shot.grams), [null, 18]);
  const { finished } = recorder.status(frame(pour('Continuous')), t0 + 6100, 0, 2);
  assert.deepEqual(finished[0].curve, [{ t: 6000, grams: 18, pulses: 0 }]);
  recorder.sample(sample('settling', 19), t0 + 6200);
  recorder.sample({ ...scale(20), owner: 0, phase: 'idle' }, t0 + 8000);
  const [other] = recorder.status(frame(idle), t0 + 9000, 0, 2).finished;
  assert.equal(other.weight, null);
  assert.equal(other.curve, undefined);
});

test('recorder: calibration pours and backflush cycles are not shots', () => {
  const recorder = shotRecorder(buttons);
  // Group 1 is calibrating its flow meter while group 2 pours a real shot.
  const both = frame(pour('Continuous', 10), pour('Continuous', 10));
  assert.deepEqual(recorder.status(both, t0, 1, 2).live.map((shot) => shot.group), [2]);
  recorder.sample(scale(150), t0 + 20_000);
  const { finished } = recorder.status(frame(idle), t0 + 30_000, 1, 2);
  assert.deepEqual(finished.map((shot) => shot.group), [2]);
  assert.equal(finished[0].curve, undefined);

  const washing = frame({ ...pour('Backflush'), cycle: 2 }, pour('Backflush'));
  assert.equal(recorder.status(washing, t0 + 40_000, 0, 2).live, undefined);
  assert.deepEqual(recorder.status(frame(idle), t0 + 50_000, 0, 2), { live: undefined, finished: [] });
});
