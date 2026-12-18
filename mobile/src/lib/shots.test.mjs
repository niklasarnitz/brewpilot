import test from 'node:test';
import assert from 'node:assert/strict';
import { doseDrafts, doseUnit, formatDose, parseDose, toMl, toPulses } from './doses.ts';

test('doses: ml and pulses round to the nearest pulse and back to 0.1 ml', () => {
  assert.equal(toMl(390, 1950), 200);
  assert.equal(toPulses(36.3, 1950), 71); // 70.785
  assert.equal(toPulses(36.1, 1950), 70); // 70.395
  assert.equal(formatDose(71, 1950), '36.4');
  assert.equal(formatDose(71, null), '71');
  assert.equal(parseDose('36,3', 1950), 71);
  assert.equal(parseDose('36.35', 1950), 0);
  assert.equal(parseDose('0.2', 1950), 0); // rounds to 0 pulses
  assert.equal(parseDose('9999', null), 9999);
  assert.equal(parseDose('10000', null), 0);
  assert.equal(parseDose('12.5', null), 0);
  assert.equal(parseDose('6000', 1950), 0); // 11700 pulses
  // Typing back the shown value keeps the saved pulses.
  for (let p = 1; p < 2000; p++) assert.equal(parseDose(formatDose(p, 1950), 1950), p);
});

test('dose form: drafts follow the calibrated unit, so a unit change needs fresh drafts', () => {
  const pulses = [70, 140, 0, 390];
  assert.deepEqual(doseDrafts(pulses, null), ['70', '140', '', '390']);
  assert.deepEqual(doseDrafts(pulses, 1950), ['35.9', '71.8', '', '200.0']);
  // The old drafts "70" re-read after calibrating are 70 ml, about twice the saved dose.
  assert.equal(parseDose('70', 1950), 137);
  assert.notEqual(parseDose('70', 1950), 70);
  assert.deepEqual(doseUnit([1950, 0], [true, true]), { calibrated: [1950, null], perLitre: 1950, other: null });
  assert.deepEqual(doseUnit([0, 2000], [true, true]).perLitre, 2000);
  assert.deepEqual(doseUnit([1950, 2000], [true, true]).other, 2000);
  assert.equal(doseUnit([1950, 2000], [false, true]).perLitre, 2000);
  assert.equal(doseUnit([1950, 2000], [false, false]).perLitre, null);
});
