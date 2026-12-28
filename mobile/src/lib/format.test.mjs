import assert from 'node:assert/strict';
import test from 'node:test';
import { formatCount, formatDate, formatDuration, parseSeconds, secondsText } from '@/lib/format';
import { changedFields, mergeStored, typeField } from '@/lib/edits';

test('counts stay exact below a million and are shortened from there, never rounded up', () => {
  const cases = [
    [0, '0'], [1n, '1'], [4212, '4212'], [9999, '9999'], [10000, '10,000'], [15820n, '15,820'], [999999, '999,999'],
    [1000000, '1 million'], [12650000n, '12.6 million'], [999999999, '999.9 million'],
    [1000000000, '1 billion'], [4294967295, '4.2 billion'], [0xffffffffffffffffn, '18,446,744,073.7 billion'],
  ];
  for (const [value, text] of cases) assert.equal(formatCount(value), text);
});

test('durations show their two largest units without empty ones', () => {
  const minute = 60, hour = 3600, day = 86400;
  const cases = [
    [0, '0 s'], [0.9, '0 s'], [59.9, '59 s'], [minute, '1 min'], [125, '2 min 5 s'], [hour - 1, '59 min 59 s'],
    [hour, '1 h'], [hour + 59, '1 h'], [3 * hour + 5 * minute, '3 h 5 min'], [day - 1, '23 h 59 min'],
    [day, '1 d'], [day + 59 * minute, '1 d'], [3 * day + 5 * hour, '3 d 5 h'], [12345 * day, '12,345 d'],
  ];
  for (const [seconds, text] of cases) assert.equal(formatDuration(seconds), text);
});

test('dates name today, otherwise the day, and the year if it is another one', (t) => {
  t.mock.timers.enable({ apis: ['Date'], now: new Date(2026, 5, 15, 12) });
  const now = new Date();
  assert.match(formatDate(now.getTime()), /^Today \d/);
  assert.doesNotMatch(formatDate(new Date(2026, 5, 14, 12).getTime()), /Today|2026/);
  assert.doesNotMatch(formatDate(new Date(2026, 0, 1).getTime()), /2026/);
  assert.match(formatDate(new Date(2025, 11, 31, 23, 59).getTime()), /2025/);
  assert.match(formatDate(new Date(2025, 5, 15, 12).getTime()), /2025/);
});

test('every stored time survives being shown and read back', () => {
  const values = [0, 1, 10, 100, 984, 1000, 5000, 27340, 27345, 70031, 0xfffffffe, 0xffffffff];
  for (let ms = 7; ms < 0xffffffff; ms = Math.ceil(ms * 1.01)) values.push(ms);
  for (const ms of values) assert.equal(parseSeconds(secondsText(ms)), ms);
  assert.equal(secondsText(5000), '5');
  assert.equal(secondsText(27340), '27.34');
  assert.equal(secondsText(1), '0.001');
});

test('seconds accept a point or a comma, up to three decimals and the range of the machine', () => {
  const cases = [
    ['5', 5000], [' 27,34 ', 27340], ['27.340', 27340], ['0.5', 500], ['0', 0], ['4294967.295', 0xffffffff], ['4294967.296', undefined],
    ['', undefined], ['.5', undefined], ['5.', undefined], ['1.2345', undefined], ['1,234.5', undefined], ['-1', undefined],
    ['1e3', undefined], ['5 s', undefined], ['9'.repeat(400), undefined],
  ];
  for (const [text, ms] of cases) assert.equal(parseSeconds(text), ms, text);
  assert.equal(parseSeconds('0', 1), undefined);
  assert.equal(parseSeconds('0.000', 1), undefined);
  assert.equal(parseSeconds('0.001', 1), 1);
});

test('an odd stored time is no change, also in another spelling', () => {
  const parse = (_, text) => parseSeconds(text, 1);
  const edits = mergeStored(undefined, { pump: secondsText(27340), pause: secondsText(5003) }, parse);
  assert.deepEqual(changedFields(edits, parse), []);
  assert.deepEqual(changedFields(typeField(edits, 'pump', '27,340'), parse), []);
  const changed = typeField(edits, 'pump', '27.3');
  assert.deepEqual(changedFields(changed, parse), ['pump']);
  assert.equal(parse('pause', changed.pause.draft), 5003);
});
