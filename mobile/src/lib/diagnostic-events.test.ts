import { expect, test } from 'vitest';
import { type DiagnosticEvent, type DiagnosticTotal, readEvents } from '@/ble/machine-settings';
import { flowLabel, newEvents, occurredFaults, occurrenceLabel, stampLabel } from '@/lib/diagnostic-events';
import { assert } from '@/test/assert';

const event = (uptimeSeconds: number): DiagnosticEvent => ({
  at: { boot: 1, uptimeSeconds, unixSeconds: 0 }, measurement: 0, code: 9, context: 0, source: 2, severity: 1, firmware: '1',
});

test('an event without a clock time says how long the machine was on', () => {
  assert.strictEqual(stampLabel({ boot: 4, uptimeSeconds: 11_100, unixSeconds: 0 }), 'Boot 4, 3 h 5 min after the start');
  assert.strictEqual(stampLabel({ boot: 0, uptimeSeconds: 0, unixSeconds: 0 }), 'Unknown boot, 0 s after the start');
  assert.match(stampLabel({ boot: 4, uptimeSeconds: 30, unixSeconds: Date.now() / 1000 }), /^Today /);
});

test('a flow meter says how long ago its last pulse was', () => {
  assert.strictEqual(flowLabel({ pulses: 15_820, sampleMs: 11_099_000n, lastEdgeMs: 9_120_000 }), '15,820 pulses · 32\u00A0min\u00A0ago');
  assert.strictEqual(flowLabel({ pulses: 3, sampleMs: 5000n, lastEdgeMs: 5000 }), '3 pulses · 0\u00A0s\u00A0ago');
  assert.strictEqual(flowLabel({ pulses: 0, sampleMs: 5000n, lastEdgeMs: 0 }), '0 pulses');
  // The machine has been on for more than 2^32 ms.
  assert.strictEqual(flowLabel({ pulses: 3, sampleMs: 0x100000000n + 2000n, lastEdgeMs: 0xFFFFFFFF }), '3 pulses · 2\u00A0s\u00A0ago');
});

const at = (boot: number, uptimeSeconds: number) => ({ boot, uptimeSeconds, unixSeconds: 0 });

test('fault totals list what occurred, active faults first and then the latest', () => {
  const never = { count: 0, active: 0, first: at(0, 0), last: at(0, 0) };
  const old = { count: 7, active: 0, first: at(1, 5), last: at(2, 900) };
  const recent = { count: 1, active: 0, first: at(3, 10), last: at(3, 10) };
  const active = { count: 2, active: 1, first: at(1, 5), last: at(1, 60) };
  const cleared = { ...never, active: 4 };
  const codes = (totals: readonly DiagnosticTotal[]) => occurredFaults(totals).map(({ code }) => code);
  assert.deepStrictEqual(codes([never, old, never, recent, cleared, active]), [5, 4, 3, 1]);
  assert.deepStrictEqual(codes([never, never]), []);
  // A failed save of the cleaning settings may be long over, as on the Machine tab.
  assert.deepStrictEqual(occurredFaults([never, { ...cleared, active: 0b1000 }]), []);
  assert.strictEqual(occurredFaults([never, { ...old, active: 0b1001 }])[0].active, 1);
  assert.strictEqual(occurrenceLabel(old), 'First: Boot 1, 5 s after the start · Last: Boot 2, 15 min after the start');
  assert.strictEqual(occurrenceLabel(recent), 'Boot 3, 10 s after the start');
  assert.match(occurrenceLabel(active), /^Active now · First: .* · Last: /);
  assert.strictEqual(occurrenceLabel(cleared), 'Active now');
  const dated = { ...at(3, 10), unixSeconds: 1_700_000_100 };
  assert.notMatch(occurrenceLabel({ ...recent, last: dated }), / /);
  assert.match(occurrenceLabel({ ...old, first: dated, last: dated }), /^First: [^ ]+ · Last: [^ ]+$/);
});

test('a repeated error in the same second is new when it shifts a full journal', async () => {
  const previous = Array.from({ length: 20 }, (_, i) => event(Math.max(1, i)));
  const shifted = [...previous.slice(1), event(19)];
  let journal = previous;
  const commands = { event: async (i: number) => ({ count: journal.length, event: journal[i] }) };
  assert.deepStrictEqual(newEvents(previous, await readEvents(commands)), []);
  const recovered = await readEvents({ event: (i: number) => {
    if (i === 3) journal = shifted;
    return commands.event(i);
  } });
  assert.deepStrictEqual(newEvents(previous, recovered), [event(19)]);
});

test('a shift between identical errors separated by another error does not replay the journal', async () => {
  const previous = Array.from({ length: 20 }, (_, i) => event(Math.max(2, i)));
  previous[1].code = 8;
  const shifted = [...previous.slice(1), event(20)];
  let journal = previous;
  const recovered = await readEvents({ event: async (i: number) => {
    if (i === 1) journal = shifted;
    return { count: journal.length, event: journal[i] };
  } });
  assert.deepStrictEqual(recovered, shifted);
});

test('a clear restarts the scan once, even if the journal keeps changing', async () => {
  let reads = 0;
  const commands = { event: async () => ++reads === 1 ? { count: 2, event: event(1) } : { count: 0, event: undefined } };
  assert.deepStrictEqual(await readEvents(commands), []);
  reads = 0;
  await expect(readEvents({ event: async (i: number) => {
    reads++;
    return i === 0 && reads < 5 ? { count: 2, event: event(1) } : { count: 0, event: undefined };
  } })).rejects.toThrow(/changed/);
  assert.strictEqual(reads, 4);
});
