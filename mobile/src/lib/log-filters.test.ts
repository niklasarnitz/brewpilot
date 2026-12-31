import { test } from 'vitest';
import { filterLogs } from '@/lib/log-filters';
import { assert } from '@/test/assert';

test('log search looks at the subsystem and the text, within the chosen subsystem', () => {
  const probe = { id: 1, time: '12:00:00', source: 'BOILER', text: 'Probe ADC error -93; fill disabled until next valid sample' };
  const fill = { id: 2, time: '12:00:01', source: 'BOILER', text: 'Start filling' };
  const lines = [probe, fill, { id: 3, time: '12:00:02', source: 'NVS', text: 'Could not read record: SCALE_ID' }];
  assert.deepStrictEqual(filterLogs(lines, 'BOILER', '  adc ERROR '), [probe]);
  assert.deepStrictEqual(filterLogs(lines, '', 'boiler'), [probe, fill]);
  assert.deepStrictEqual(filterLogs(lines, 'NVS', 'filling'), []);
  assert.deepStrictEqual(filterLogs(lines, '', ' '), lines);
});
