import test from 'node:test';
import assert from 'node:assert/strict';
import { lastingCodes } from '@/lib/faults';
import { machineCheck } from '@/lib/machine-check';

const event = (code, uptimeSeconds) => ({
  at: { boot: 1, uptimeSeconds, unixSeconds: 0 }, measurement: 0, code, context: 0, source: 2, severity: 1, firmware: '1',
});
const settle = () => new Promise((resolve) => setTimeout(resolve, 5));

function setup(t, options = {}) {
  const machine = { events: [], active: {}, calls: [], added: [], state: {}, name: 'Bar', names: [] };
  const reads = (code) => machine.calls.filter((call) => call === code).length;
  const log = async (call, value) => { machine.calls.push(call); await undefined; return value; };
  const check = machineCheck({
    commands: {
      event: (i) => log('event', { count: machine.events.length, event: machine.events[i] }),
      total: async (code) => {
        if (machine.failing === code) throw new Error('lost');
        return log(code, { active: machine.active[code] ?? 0 });
      },
      machineName: async () => machine.name,
      counters: () => log('counters', {}),
      scaleAssignments: () => log('scales', {}),
    },
    twoGroups: true,
    awake: () => true,
    onEvents: (_, added) => machine.added.push(...added),
    onName: (name) => machine.names.push(name),
    onState: (part) => Object.assign(machine.state, part),
    ...options,
  });
  t.after(check.stop);
  return { machine, check, reads };
}

test('the first run reads the events first and every fault once, without reporting old events', async (t) => {
  const { machine, reads } = setup(t);
  await settle();
  assert.equal(machine.calls[0], 'event');
  for (const code of lastingCodes) assert.equal(reads(code), 1);
  assert.deepEqual(machine.added, []);
  assert.ok(machine.state.counters && machine.state.assignments);
  assert.deepEqual(machine.names, ['Bar']);
});

test('later runs read only active faults, new ones and those that failed', async (t) => {
  const timers = [];
  t.mock.method(globalThis, 'setTimeout', (run) => timers.push(run));
  const flush = async () => { for (let i = 0; i < 200; i++) await undefined; };
  const { machine } = setup(t);
  machine.active = { 9: 1 };
  machine.failing = 4;
  await flush();
  assert.equal(machine.state.faults[9], 1);
  const next = async () => {
    machine.calls.length = 0;
    timers.shift()();
    await flush();
    return machine.calls.filter(Number.isInteger);
  };
  machine.failing = undefined;
  assert.deepEqual(await next(), [4, 9]);
  machine.events = [event(3, 10)];
  machine.active = { 3: 1 };
  assert.deepEqual(await next(), [9, 3]); // 9 ended, 3 began.
  assert.deepEqual([machine.state.faults[9], machine.state.faults[3]], [0, 1]);
  assert.deepEqual(machine.added.map(({ code }) => code), [3]);
  assert.deepEqual(await next(), [3]);
});

test('asking during a run repeats it once afterwards, never in parallel', async (t) => {
  const { machine, check, reads } = setup(t);
  check.recheck();
  check.recheck();
  await settle();
  assert.equal(reads('counters'), 2);
  assert.equal(machine.calls.indexOf('scales') < machine.calls.lastIndexOf('event'), true);
  check.recheck();
  await settle();
  assert.equal(reads('counters'), 3);
});

test('asking while the app sleeps does not spin, and a stopped check stays silent', async (t) => {
  let looks = 0;
  const { machine, check } = setup(t, { awake: () => { looks++; return false; } });
  check.recheck();
  await settle();
  assert.equal(looks, 2);
  check.stop();
  check.recheck();
  await settle();
  assert.equal(looks, 2);
  assert.deepEqual(machine.calls, []);
});
