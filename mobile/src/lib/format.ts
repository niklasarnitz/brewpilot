// How the app writes numbers, durations and dates. The diagnostic report keeps the raw values.

const million = 1_000_000;

// Groups digits from 10,000 on and shortens millions. Shortened numbers are rounded down.
export function formatCount(value: bigint | number) {
  const count = Number(value);
  if (count < million) return groupDigits(count);
  const billions = count >= 1000 * million;
  const size = billions ? 1000 * million : million;
  return `${groupDigits(Math.floor(count / (size / 10)) / 10)} ${billions ? 'billion' : 'million'}`;
}

function groupDigits(value: number) {
  const text = String(value);
  return value < 10_000 ? text : text.replaceAll(/\B(?=(\d{3})+(?!\d))/g, ',');
}

// Weights and shot durations are stored in tenths of a gram or second.
export const tenths = (value: number) => (value / 10).toFixed(1);

// The two largest units of a duration in seconds, or fewer: "45 s", "2 min 5 s", "3 h 5 min", "3 d 5 h".
export function formatDuration(seconds: number, units = 2) {
  const total = Math.floor(seconds);
  const parts: [number, string][] = [
    [Math.floor(total / 86_400), 'd'], [Math.floor(total / 3600) % 24, 'h'], [Math.floor(total / 60) % 60, 'min'], [total % 60, 's'],
  ];
  const first = parts.findIndex(([value]) => value > 0);
  if (first === -1) return '0 s';
  return parts.slice(first, first + units).filter(([value]) => value > 0)
    .map(([value, unit]) => `${formatCount(value)} ${unit}`).join(' ');
}

// Takes Unix ms: "Today 14:03", "27 Dec 14:03", or with the year if it is not the current one.
export function formatDate(time: number, now = new Date()) {
  const date = new Date(time);
  const clock = date.toLocaleTimeString([], { hour: '2-digit', minute: '2-digit' });
  if (date.toDateString() === now.toDateString()) return `Today ${clock}`;
  const year = date.getFullYear() === now.getFullYear() ? undefined : 'numeric';
  return `${date.toLocaleDateString([], { day: 'numeric', month: 'short', year })} ${clock}`;
}

// The machine stores times in ms. Up to three decimals show and accept every one of them exactly,
// so a value the keypad learned never changes by being shown.
export const secondsText = (ms: number) => String(ms / 1000);

// Seconds to ms, with a point or a comma. Undefined if it is not a time from min to max ms. The machine stores no more than the default.
export function parseSeconds(text: string, min = 0, max = 0xFFFFFFFF) {
  const match = /^(\d+)(?:[.,](\d{1,3}))?$/.exec(text.trim());
  if (!match) return undefined;
  const ms = Number(match[1]) * 1000 + Number((match[2] ?? '').padEnd(3, '0'));
  return ms >= min && ms <= max ? ms : undefined;
}
