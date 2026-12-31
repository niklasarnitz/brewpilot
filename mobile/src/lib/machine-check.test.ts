import { afterEach, onTestFinished, test, vi } from 'vitest';
import type { DiagnosticEvent, MachineCounters } from '@/ble/machine-settings';
import { lastingCodes } from '@/lib/faults';
import { type CheckedState, machineCheck } from '@/lib/machine-check';
import { assert } from '@/test/assert';

afterEach(() => { vi.useRealTimers(); });

const event = (code: number, uptimeSeconds: number): DiagnosticEvent => ({
  at: { boot: 1, uptimeSeconds, unixSeconds: 0 }, measurement: 0, code, context: 0, source: 2, severity: 1, firmware: '1',
});
const settle = () => new Promise((resolve) => setTimeout(resolve, 5));
const flush = async () => { for (let i = 0; i < 200; i++) await Promise.resolve(); };
const stamp = { boot: 0, uptimeSeconds: 0, unixSeconds: 0 };
const counters: MachineCounters = {
  reliable: true, groups: [[], []], machine: [], sinceCleaning: [0n, 0n], reminders: [false, false], concurrent: false,
};

function setup(options: Partial<Parameters<typeof machineCheck>[0]> = {}) {
  const machine: {
    active: Record<number, number>; added: DiagnosticEvent[]; calls: (number | string)[];
    events: DiagnosticEvent[]; failing?: number; state: Partial<CheckedState>;
  } = { events: [], active: {}, calls: [], added: [], state: {} };
  const reads = (code: number | string) => machine.calls.filter((call) => call === code).length;
  const log = async <T>(call: number | string, value: T) => { machine.calls.push(call); await Promise.resolve(); return value; };
  const check = machineCheck({
    commands: {
      event: (i: number) => log('event', { count: machine.events.length, event: machine.events[i] }),
      total: async (code: number) => {
        if (machine.failing === code) throw new Error('lost');
        return log(code, { count: 0, active: machine.active[code] ?? 0, first: stamp, last: stamp });
      },
      counters: () => log('counters', counters),
      scaleAssignments: () => log('scales', { primary: undefined, secondary: undefined }),
    },
    twoGroups: true,
    awake: () => true,
    onEvents: (_, added) => machine.added.push(...added),
    onState: (part) => Object.assign(machine.state, part),
    ...options,
  });
  onTestFinished(() => check.stop());
  return { machine, check, reads };
}

test('the first run reads the events first and every fault once, without reporting old events', async () => {
  const { machine, reads } = setup();
  await settle();
  assert.strictEqual(machine.calls[0], 'event');
  for (const code of lastingCodes) assert.strictEqual(reads(code), 1);
  assert.deepStrictEqual(machine.added, []);
  assert.ok(machine.state.counters && machine.state.assignments);
});

test('later runs read only active faults, new ones and those that failed', async () => {
  vi.useFakeTimers({ toFake: ['setTimeout', 'clearTimeout'] });
  const { machine } = setup();
  machine.active = { 9: 1 };
  machine.failing = 4;
  await flush();
  assert.exists(machine.state.faults);
  assert.strictEqual(machine.state.faults[9], 1);
  const next = async () => {
    machine.calls.length = 0;
    vi.advanceTimersByTime(30_000);
    await flush();
    return machine.calls.filter(Number.isInteger);
  };
  machine.failing = undefined;
  assert.deepStrictEqual(await next(), [4, 9]);
  machine.events = [event(3, 10)];
  machine.active = { 3: 1 };
  assert.deepStrictEqual(await next(), [9, 3]); // 9 ended, 3 began.
  assert.deepStrictEqual([machine.state.faults[9], machine.state.faults[3]], [0, 1]);
  assert.deepStrictEqual(machine.added.map(({ code }) => code), [3]);
  assert.deepStrictEqual(await next(), [3]);
});

test('asking during a run repeats it once afterwards, never in parallel', async () => {
  const { machine, check, reads } = setup();
  check.recheck();
  check.recheck();
  await settle();
  assert.strictEqual(reads('counters'), 2);
  assert.strictEqual(machine.calls.indexOf('scales') < machine.calls.lastIndexOf('event'), true);
  check.recheck();
  await settle();
  assert.strictEqual(reads('counters'), 3);
});

test('asking while the app sleeps does not spin, and a stopped check stays silent', async () => {
  let looks = 0;
  const { machine, check } = setup({ awake: () => { looks++; return false; } });
  check.recheck();
  await settle();
  assert.strictEqual(looks, 2);
  check.stop();
  check.recheck();
  await settle();
  assert.strictEqual(looks, 2);
  assert.deepStrictEqual(machine.calls, []);
});
