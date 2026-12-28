import assert from 'node:assert/strict';
import test from 'node:test';
import { readEvents } from '@/ble/machine-settings';
import { newEvents } from '@/lib/diagnostic-events';

const event = (uptimeSeconds) => ({
  at: { boot: 1, uptimeSeconds, unixSeconds: 0 }, measurement: 0, code: 9, context: 0, source: 2, severity: 1, firmware: '1',
});

test('a repeated error in the same second is new when it shifts a full journal', async () => {
  const previous = Array.from({ length: 20 }, (_, i) => event(Math.max(1, i)));
  const shifted = [...previous.slice(1), event(19)];
  let journal = previous;
  const commands = { event: async (i) => ({ count: journal.length, event: journal[i] }) };
  assert.deepEqual(newEvents(previous, await readEvents(commands)), []);
  await assert.rejects(readEvents({ event: (i) => {
    if (i === 3) journal = shifted;
    return commands.event(i);
  } }), /shifted/);
  assert.deepEqual(newEvents(previous, await readEvents(commands)), [event(19)]);
});
