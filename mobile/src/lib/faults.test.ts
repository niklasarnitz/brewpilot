import { test } from 'vitest';
import { decode, type Snapshot } from '@/ble/protocol';
import type { Session } from '@/context/machine';
import { type ActiveFaults, currentFaults } from '@/lib/faults';
import { assert } from '@/test/assert';

type Balance = NonNullable<Session['balance']>;
type Scale = Balance['groups'][number];
type Options = Omit<Parameters<typeof currentFaults>[0], 'active' | 'snapshot'>;
const asSnapshot = (part: Partial<Snapshot>) => part as Snapshot;
const asGroup = (part: Partial<Snapshot['groups'][number]>) => part as Snapshot['groups'][number];

const group = asGroup({ enabled: true, extracting: false, noFlow: false, cycle: 0 });
const pouring = { ...group, extracting: true };
const machine = (groups: Snapshot['groups'], boilerFillWarning = false) => asSnapshot({ groups, boilerFillWarning });
const single = { ...group, enabled: false };
const faults = (snapshot: Snapshot, active: ActiveFaults = {}, more: Options = {}) => currentFaults({ snapshot, active, ...more });

test('a healthy machine has no faults, also before anything was read', () => {
  assert.deepStrictEqual(faults(machine([group, single])), []);
  assert.deepStrictEqual(faults(machine([pouring, single]), { 0: 0, 9: 0 }, { settings: { doseState: 'loaded' } }), []);
});

test('several faults show at once, with the group only on machines with two', () => {
  const blocked = { ...pouring, noFlow: true };
  const two = faults(machine([{ ...group, cycle: 2 }, blocked], true), { 9: 1, 3: 0b100 });
  assert.strictEqual(two.length, 5);
  assert.match(two[0], /boiler has been filling/);
  assert.match(two[1], /Cleaning and brewing/);
  assert.match(two[2], /^Group 2: No flow/);
  assert.deepStrictEqual(two.slice(3), ['Shot history save failed.', 'Boiler probe read failed.']);
  assert.match(faults(machine([blocked, single]))[0], /^No flow/);
});

test('a lasting fault ends with its bit and shows again when it returns', () => {
  const state = machine([group, single]);
  assert.deepStrictEqual([1, 0, 1].map((bit) => faults(state, { 9: bit }).length), [1, 0, 1]);
});

test('unreadable settings are one line, and doses are not named twice', () => {
  const state = machine([group, single]);
  assert.deepStrictEqual(faults(state, { 0: 0b1011 }), ['Unreadable settings: Doses, Scale, Cleaning.']);
  const unavailable: Options = { settings: { doseState: 'unavailable' } };
  assert.deepStrictEqual(faults(state, { 0: 0b1011 }, unavailable).slice(1), ['Unreadable settings: Scale, Cleaning.']);
  assert.strictEqual(faults(state, { 0: 1 }, unavailable).length, 1);
});

test('a failed save of the cleaning settings does not stay in the list', () => {
  const state = machine([group, single]);
  assert.deepStrictEqual(faults(state, { 1: 0b1000 }), []);
  assert.deepStrictEqual(faults(state, { 1: 0b1001 }), ['Settings save failed: Doses.']);
  assert.deepStrictEqual(faults(state, { 0: 0b1000 }), ['Unreadable settings: Cleaning.']);
});

const balance = (groups: Scale[], more: Partial<Pick<Balance, 'mode' | 'monitorLost'>> = {}) => ({ balance: { mode: 1, monitorLost: false, groups, ...more } });

test('a scale lost during a weighed shot warns that water keeps running', () => {
  const lost: Scale = { link: 4, phase: 'running', grams: null };
  const ready: Scale = { link: 3, phase: 'running', grams: 12 };
  const idle: Scale = { link: 4, phase: 'idle', grams: null };
  const both = machine([pouring, pouring]);
  assert.match(faults(both, {}, balance([ready, lost])).join(','), /^Group 2: Scale signal lost\. Water keeps running/);
  assert.strictEqual(faults(both, {}, balance([ready, { ...lost, link: 1 }])).length, 1); // Reconnecting to the scale.
  assert.deepStrictEqual(faults(both, {}, balance([ready, idle])), []); // Continuous does not use it.
  assert.deepStrictEqual(faults(both, {}, balance([ready, lost], { monitorLost: true })), []);
  assert.deepStrictEqual(faults(both, {}, balance([ready, lost], { mode: 0 })), []); // Program by weight stops by itself.
});

test('the status of the machine itself carries the warnings', () => {
  const state = decode(Buffer.from([2, 0x28, 0, 7, 0xA0, 0, 0, 1, ...Buffer.alloc(12)]));
  assert.strictEqual(faults(state).length, 2);
});
