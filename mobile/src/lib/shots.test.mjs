import test from 'node:test';
import assert from 'node:assert/strict';
import { flowOf, fromRecord, mergeShots, resolveTime } from './shots.ts';
import { doseDrafts, doseUnit, formatDose, parseDose, toMl, toPulses } from './doses.ts';

const now = { ms: 1_800_000_000_000, boot: 4, uptime: 1000 };

test('shot time: Unix time, else counted back within the same boot, else unknown', () => {
  assert.equal(resolveTime({ unix: 1765700000, boot: 1, uptime: 5 }, now), 1765700000000);
  assert.equal(resolveTime({ unix: 0, boot: 4, uptime: 940 }, now), now.ms - 60_000);
  assert.equal(resolveTime({ unix: 0, boot: 3, uptime: 940 }, now), null);
  // A record from after the reported uptime cannot be placed.
  assert.equal(resolveTime({ unix: 0, boot: 4, uptime: 1001 }, now), null);
});

const base = {
  outcome: 0, byWeight: true, programming: false, duration: 280, pulses: 400,
  targetPulses: 0, targetWeight: 360, weight: 362, correction: 8, button: 1, group: 1,
};

test('merge: a live shot and its record become one entry with the settled values and the curve', () => {
  const curve = [{ t: 0, grams: 0, pulses: 0 }];
  const live = { ...base, key: 'live-1', boot: 4, seq: null, uptime: 998, time: 900, weight: 340, outcome: null, curve };
  const record = { ...base, key: '4-12', boot: 4, seq: 12, uptime: 1000, time: null };
  const merged = mergeShots([live], [record]);
  assert.equal(merged.length, 1);
  assert.deepEqual(merged[0], { ...record, time: 900, curve });
  // The same record arriving again, or first, changes nothing.
  assert.deepEqual(mergeShots(merged, [record]), merged);
  assert.deepEqual(mergeShots([record], [live]), merged);
  // The other group or another boot is a different shot.
  assert.equal(mergeShots([live], [{ ...record, group: 2 }]).length, 2);
  assert.equal(mergeShots([live], [{ ...record, boot: 5, key: '5-12' }]).length, 2);
  // Equal seq in another boot is a different shot.
  assert.equal(mergeShots([record], [{ ...record, boot: 5, key: '5-12' }]).length, 2);
});

test('merge: after a machine reset, a new shot with a reused boot and seq is a second shot', () => {
  const record = { ...base, seq: 1, boot: 1, uptime: 300, unix: 0 };
  const curve = [{ t: 0, grams: 0, pulses: 0 }];
  // A row saved by an app version that keyed records by boot and seq only.
  const stored = { ...fromRecord(record, now), key: '1-1', time: 900, curve };
  // The machine sending the stored shot again changes nothing but its key.
  const again = mergeShots([stored], [fromRecord(record, now)]);
  assert.equal(again.length, 1);
  assert.deepEqual(again[0].curve, curve);
  // Erased and reflashed, it counts from 1 again: another shot, later after power-on.
  const reset = fromRecord({ ...record, uptime: 420, duration: 310, weight: 371 }, now);
  for (const list of [mergeShots([stored], [reset]), mergeShots(again, [reset])]) {
    assert.equal(list.length, 2);
    assert.equal(new Set(list.map((s) => s.key)).size, 2);
    assert.deepEqual(list.find((s) => s.duration === 280).curve, curve);
    assert.equal(list.find((s) => s.duration === 310).curve, undefined);
    assert.equal(list.find((s) => s.duration === 310).weight, 371);
    // Reading the history again on the next connect keeps both.
    const reread = mergeShots(list, [reset]);
    assert.deepEqual(reread.map((s) => s.key), list.map((s) => s.key));
    assert.equal(reread.find((s) => s.duration === 310).curve, undefined);
  }
});

test('merge: newest first, unknown times last', () => {
  const shot = (seq, time) => ({ ...base, key: `1-${seq}`, boot: 1, seq, uptime: seq * 100, time });
  const list = mergeShots([], [shot(1, 10), shot(2, null), shot(3, 30), shot(4, null)]);
  assert.deepEqual(list.map((s) => s.seq), [3, 1, 4, 2]);
});

test('flow: grams per second over about a second, skipping unknown weights', () => {
  const curve = [0, 250, 500, 750, 1000, 1250].map((t, i) => ({ t, grams: i === 2 ? null : i, pulses: 0 }));
  const flow = flowOf(curve);
  assert.deepEqual(flow.map((p) => p.t), [750, 1000, 1250]);
  assert.equal(flow[1].flow, 4);
  assert.ok(Math.abs(flow[2].flow - 4) < 1e-9);
});

test('doses: ml and pulses round to the nearest pulse and back to 0.1 ml', () => {
  assert.equal(toMl(390, 1950), 200);
  assert.equal(toPulses(36.3, 1950), 71); // 70.785
  assert.equal(toPulses(36.1, 1950), 70); // 70.395
  assert.equal(formatDose(71, 1950), '36.4');
  assert.equal(formatDose(71, null), '71');
  assert.equal(parseDose('36,3', 1950), 71);
  assert.equal(parseDose('36.35', 1950), 71);
  assert.equal(parseDose('0.2', 1950), 0); // rounds to 0 pulses
  assert.equal(parseDose('9999', null), 9999);
  assert.equal(parseDose('10000', null), 10000);
  assert.equal(parseDose('4294967295', null), 4294967295);
  assert.equal(parseDose('4294967296', null), 0);
  assert.equal(parseDose('0', null), 0);
  assert.equal(parseDose('-1', null), 0);
  assert.equal(parseDose('12.5', null), 0);
  assert.equal(parseDose('6000', 1950), 11700);
  assert.equal(parseDose('10000,5', 2000), 20001);
  for (const p of [1, 10000, 65536, 4294967295])
    assert.equal(parseDose(formatDose(p, 65535), 65535), p);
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
