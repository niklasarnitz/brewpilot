import { afterEach, test, vi } from 'vitest';
import { formatCount, formatDate, formatDuration, parseSeconds, secondsText } from '@/lib/format';
import { assert } from '@/test/assert';

afterEach(() => { vi.useRealTimers(); });

test('counts stay exact below a million and are shortened from there, never rounded up', () => {
  const cases: [bigint | number, string][] = [
    [0, '0'], [1n, '1'], [4212, '4212'], [9999, '9999'], [10_000, '10,000'], [15_820n, '15,820'], [999_999, '999,999'],
    [1_000_000, '1 million'], [12_650_000n, '12.6 million'], [999_999_999, '999.9 million'],
    [1_000_000_000, '1 billion'], [4_294_967_295, '4.2 billion'], [0xFFFFFFFFFFFFFFFFn, '18,446,744,073.7 billion'],
  ];
  for (const [value, text] of cases) assert.strictEqual(formatCount(value), text);
});

test('durations show their two largest units without empty ones', () => {
  const minute = 60, hour = 3600, day = 86_400;
  const cases: [number, string][] = [
    [0, '0 s'], [0.9, '0 s'], [59.9, '59 s'], [minute, '1 min'], [125, '2 min 5 s'], [hour - 1, '59 min 59 s'],
    [hour, '1 h'], [hour + 59, '1 h'], [3 * hour + 5 * minute, '3 h 5 min'], [day - 1, '23 h 59 min'],
    [day, '1 d'], [day + 59 * minute, '1 d'], [3 * day + 5 * hour, '3 d 5 h'], [12_345 * day, '12,345 d'],
  ];
  for (const [seconds, text] of cases) assert.strictEqual(formatDuration(seconds), text);
});

test('dates name today, otherwise the day, and the year if it is another one', () => {
  vi.useFakeTimers({ toFake: ['Date'], now: new Date(2026, 5, 15, 12) });
  const now = new Date();
  assert.match(formatDate(now.getTime()), /^Today \d/);
  assert.notMatch(formatDate(new Date(2026, 5, 14, 12).getTime()), /Today|2026/);
  assert.notMatch(formatDate(new Date(2026, 0, 1).getTime()), /2026/);
  assert.match(formatDate(new Date(2025, 11, 31, 23, 59).getTime()), /2025/);
  assert.match(formatDate(new Date(2025, 5, 15, 12).getTime()), /2025/);
});

test('every stored time survives being shown and read back', () => {
  const values = [0, 1, 10, 100, 984, 1000, 5000, 27_340, 27_345, 70_031, 0xFFFFFFFE, 0xFFFFFFFF];
  for (let ms = 7; ms < 0xFFFFFFFF; ms = Math.ceil(ms * 1.01)) values.push(ms);
  for (const ms of values) assert.strictEqual(parseSeconds(secondsText(ms)), ms);
  assert.strictEqual(secondsText(5000), '5');
  assert.strictEqual(secondsText(27_340), '27.34');
  assert.strictEqual(secondsText(1), '0.001');
});

test('seconds accept a point or a comma, up to three decimals and the range of the machine', () => {
  const cases: [string, number | undefined][] = [
    ['5', 5000], [' 27,34 ', 27_340], ['27.340', 27_340], ['0.5', 500], ['0', 0], ['4294967.295', 0xFFFFFFFF], ['4294967.296', undefined],
    ['', undefined], ['.5', undefined], ['5.', undefined], ['1.2345', undefined], ['1,234.5', undefined], ['-1', undefined],
    ['1e3', undefined], ['5 s', undefined], ['9'.repeat(400), undefined],
  ];
  for (const [text, ms] of cases) assert.strictEqual(parseSeconds(text), ms, text);
  assert.strictEqual(parseSeconds('0', 1), undefined);
  assert.strictEqual(parseSeconds('0.000', 1), undefined);
  assert.strictEqual(parseSeconds('0.001', 1), 1);
  assert.strictEqual(parseSeconds('20', 1, 20_000), 20_000);
  assert.strictEqual(parseSeconds('20.001', 1, 20_000), undefined);
});
