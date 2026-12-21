import test from 'node:test';
import assert from 'node:assert/strict';
import { doneStep, learnedDose, programStep, programSteps, weightBar } from './program-progress.ts';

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
