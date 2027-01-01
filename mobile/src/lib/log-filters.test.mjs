import assert from 'node:assert/strict';
import test from 'node:test';
import { filterLogs } from '@/lib/log-filters';

test('log search looks at the subsystem and the text, within the chosen subsystem', () => {
  const probe = { source: 'BOILER', text: 'Probe ADC error -93; fill disabled until next valid sample' };
  const fill = { source: 'BOILER', text: 'Start filling' };
  const lines = [probe, fill, { source: 'NVS', text: 'Could not read record: SCALE_ID' }];
  assert.deepEqual(filterLogs(lines, 'BOILER', '  adc ERROR '), [probe]);
  assert.deepEqual(filterLogs(lines, '', 'boiler'), [probe, fill]);
  assert.deepEqual(filterLogs(lines, 'NVS', 'filling'), []);
  assert.deepEqual(filterLogs(lines, '', ' '), lines);
});
