import assert from 'node:assert/strict';
import test from 'node:test';
import { filterLogs } from '@/lib/log-filters';

test('log search combines subsystem and known severity without classifying unknown text as a notice', () => {
  const error = { source: 'BOILER', text: 'Probe ADC error -93; fill disabled until next valid sample' };
  const unknown = { source: 'BOILER', text: 'New boiler error format' };
  const lines = [error, unknown, { source: 'NVS', text: 'Could not read record: SCALE_ID' }, { source: 'NOTICE', text: 'Dose unset' }];
  assert.deepEqual(filterLogs(lines, 'BOILER', 3, '  adc ERROR '), [error]);
  assert.deepEqual(filterLogs(lines, '', 4, 'boiler'), [unknown]);
  assert.deepEqual(filterLogs(lines, 'BOILER', 1, ''), []);
  assert.equal(filterLogs(lines, '', 0, '').length, lines.length);
});

test('the error filter includes a failed update confirmation and leaves a successful one unclassified', () => {
  const failed = { source: 'OTA', text: 'Confirming new image FAILED (0x103)' };
  const success = { source: 'OTA', text: 'Confirming new image succeeded (0x0)' };
  assert.deepEqual(filterLogs([failed, success], 'OTA', 3, ''), [failed]);
});
