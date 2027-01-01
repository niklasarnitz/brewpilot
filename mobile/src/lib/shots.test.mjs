import assert from 'node:assert/strict';
import test from 'node:test';
import { doseName, spokenDose, weighedTarget, weighedTenths } from '@/lib/doses';
import { pulseCount, shotDetails, shotOutcome, shotTarget, shotTime } from '@/lib/shot-format';
import { chartAxis, flowOf, samplesMissing, wholeTenths } from '@/lib/shots';

test('a dose is called by its current name, or its key label without one', () => {
  const settings = { doseState: 'loaded', names: ['Espresso', '  ', '', ' Lungo '] };
  assert.deepEqual([0, 1, 2, 3, 4].map((button) => doseName(settings, button)),
    ['Espresso', 'Left double', 'Right single', 'Lungo', 'Continuous']);
  assert.equal(doseName({ ...settings, doseState: 'unavailable' }, 0), 'Left single');
  assert.equal(doseName(undefined, 0), 'Left single');
  assert.equal(doseName(settings, -1), 'Shot');
});

test('screen readers hear the key of a named dose once', () => {
  assert.equal(spokenDose('Espresso', 0), 'Espresso, Left single');
  assert.equal(spokenDose('Left single', 0), 'Left single');
  assert.equal(spokenDose('Left single', 1), 'Left single, Left double');
  assert.equal(spokenDose('Shot', -1), 'Shot');
});

test('a shot names its group next to the time, only on a machine with two', () => {
  const shot = { time: Date.now(), group: 2 };
  assert.match(shotTime(shot, true), /^Today .+ · Group 2$/);
  assert.doesNotMatch(shotTime(shot, false), /Group/);
  assert.match(shotTime({ ...shot, estimatedTime: true }, true), / \(estimated\) · Group 2$/);
  assert.equal(shotTime({ time: null, group: 1 }, true), 'Time unknown · Group 1');
  assert.doesNotMatch(shotTime(shot, true, new Date(shot.time + 86_400_000)), /Today/); // The list stayed open.
  // A capture without a summary may not know its group.
  assert.equal(shotTime({ time: null, group: 0 }, true), 'Time unknown');
});

test('pulses show their target if there is one', () => {
  assert.equal(pulseCount(4212, 4200), '4212 / 4200 pulses');
  assert.equal(pulseCount(65_535, 0), '65,535 pulses');
});

test('flow: grams per second over about a second, skipping unknown weights', () => {
  const curve = [0, 250, 500, 750, 1000, 1250].map((t, i) => ({ t, grams: i === 2 ? null : i, pulses: 0 }));
  const flow = flowOf(curve);
  assert.deepEqual(flow.map((p) => p.t), [750, 1000, 1250]);
  assert.equal(flow[1].v, 4);
  assert.ok(Math.abs(flow[2].v - 4) < 1e-9);
});

test('chart axis: ordinary shots share one scale and larger ones extend it in round steps', () => {
  const steps = [10, 20, 50];
  for (const grams of [0, 18, 40]) assert.deepEqual(chartAxis(grams, 40, steps), { step: 10, top: 40 });
  assert.deepEqual(chartAxis(40.1, 40, steps), { step: 20, top: 60 });
  assert.deepEqual(chartAxis(230, 40, steps), { step: 50, top: 250 }); // Beyond the largest step it adds steps.
});

test('doses: a weighed shot and its flow give the weight of a target and the target of a weight', () => {
  const weighed = { amount: 2500, tenths: 420, flow: 16_000 }; // 2500 pulses poured 42.0 g, 0.016 g per pulse
  assert.equal(weighedTenths(weighed, 2500), 420);
  assert.equal(weighedTenths(weighed, 2750), 460); // 250 pulses × 0.016 g = 4.0 g more
  assert.equal(weighedTarget(weighed, 430), 2563); // 1.0 g / 0.016 g = 62.5 pulses more
  assert.equal(weighedTarget(weighed, 420), 2500);
  assert.equal(weighedTarget(weighed, 10), 1); // 2500 - 2562.5 would be negative
  // 1000 pulses poured 10.0 g at 0.02 g per pulse: 450 fewer pulses leave 1.0 g, one more fewer is too little.
  assert.equal(weighedTenths({ amount: 1000, tenths: 100, flow: 20_000 }, 550), 10);
  assert.equal(weighedTenths({ amount: 1000, tenths: 100, flow: 20_000 }, 549), undefined); // 0.98 g
  assert.equal(weighedTenths(weighed, 0), undefined);
  assert.equal(weighedTenths({ amount: 0, tenths: 0, flow: 0 }, 2500), undefined);
  // Timed: 30 s poured 36.0 g at 1.2 mg per ms, so one more second adds 1.2 g.
  assert.equal(weighedTenths({ amount: 30_000, tenths: 360, flow: 1200 }, 31_000), 372);
});

test('the details of a shot name its pulses and its early stop once', () => {
  const shot = {
    boot: 41, seq: 430, outcome: 0, byWeight: true, programming: false, pulses: 4188, targetPulses: 0, weight: 362, correction: 12,
  };
  assert.deepEqual(shotDetails(shot), [
    ['Flow meter', '4188 pulses'], ['Control', 'Weight'], ['Result', 'Finished · Stopped 1.2 g early'], ['Record', '#430 · power-on 41'],
  ]);
  assert.equal(shotOutcome({ ...shot, outcome: 1 }), 'Stopped');
  assert.deepEqual(shotDetails({ ...shot, byWeight: false, targetPulses: 4200, weight: null, correction: 0 }).slice(0, 2), [
    ['Control', 'Flow meter'], ['Result', 'Finished'], // The pulses stand in place of the weight.
  ]);
  assert.equal(shotTarget({ targetPulses: 4200, targetWeight: 0, weight: null }), 'Target 4200');
  assert.equal(shotTarget({ targetPulses: 4200, targetWeight: 0, weight: 362 }), 'Target 4200 pulses');
  assert.equal(shotTarget({ targetPulses: 0, targetWeight: 360, weight: 362 }), 'Target 36.0 g');
  assert.equal(shotTarget({ targetPulses: 0, targetWeight: 0, weight: null }), '');
  assert.deepEqual(shotDetails({ ...shot, incomplete: true }), [['Record', 'No machine summary received']]);
});

test('a curve says if samples are missing at its start, in between or at its end', () => {
  const curve = [0, 1, 2].map((i) => ({ t: i * 250, index: String(i), grams: 0, pulses: 0 }));
  assert.equal(samplesMissing(curve, 0.5), false);
  assert.equal(samplesMissing(curve, 1.6), true);
  assert.equal(samplesMissing(curve.slice(1), 0.5), true);
  assert.equal(samplesMissing([curve[0], curve[2]], 0.5), true);
  assert.equal(samplesMissing([], 10), false);
});

test('a time from the app is cut off to tenths like the one in the machine record', () => {
  for (let ms = 5000; ms < 90_000; ms++) assert.equal(wholeTenths(ms / 1000), Math.floor(ms / 100));
});
