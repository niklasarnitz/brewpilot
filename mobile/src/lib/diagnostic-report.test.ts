import { test } from 'vitest';
import type { Board } from '@/ble/firmware';
import type { DiagnosticEvent, DiagnosticTotal, MachineCounters, MachineHealth, MachineSettings } from '@/ble/machine-settings';
import type { Snapshot } from '@/ble/protocol';
import { diagnosticReport } from '@/lib/diagnostic-report';
import { assert } from '@/test/assert';

const unavailable = { settings: 'unavailable', controller: 'unavailable', counters: 'unavailable',
  events: 'unavailable', totals: 'unavailable', logs: 'unavailable' };

// The report is JSON. The tests name the members they read.
type Report = {
  availability: Record<string, string>;
  controller: { flow: unknown };
  counters: { groups: unknown };
  events: unknown;
  logs: unknown;
  settings: unknown;
  totalsByCode: unknown;
};
const parseReport = (text: string) => JSON.parse(text) as Report;

test('report keeps diagnostic settings and live health without exporting credentials or identifiers', () => {
  const board: Board = {
    machine: 'la-cimbali-m29-select', pcb: '0.3', firmware: 'v0.1.4-2-g1234567', protocol: 4,
    name: 'BrewPilot-M29-AABBCCDDEEFF',
  };
  const group: Snapshot['groups'][number] & { extra: string } = {
    enabled: true, extracting: true, noFlow: false, taring: false, settling: false, button: 'Left single', cycle: 0,
    pulses: 92, target: 0, extra: 'group-secret',
  };
  const snapshot: Snapshot = {
    model: 'La Cimbali M29 Select', uptime: 81, filling: true, boilerFillWarning: false, pump: true,
    tea: false, meters: false, programming: 'Off',
    groups: [
      group,
      { enabled: true, extracting: false, noFlow: true, taring: false, settling: false, button: 'Left single', cycle: 0, pulses: 0, target: 0 },
    ],
  };
  const input = {
    board,
    dosing: { pulses: [0, 220, 400, 0], names: ['private drink name'] },
    balance: { mode: 1, targets: [250, 320, 400, 510], link: 4, monitorLost: false, scaleId: 'scale-id' },
    mqtt: {
      link: 0,
      config: {
        ssid: 'shop-network', host: 'private.broker', port: 8883, username: 'broker-user',
        wifiPassword: 'wifi-secret', mqttPassword: 'broker-secret', apiToken: 'lan-secret',
      },
    },
    snapshot,
    credentials: { bearer: 'auth-secret' },
    lines: [],
  };
  assert.deepStrictEqual(JSON.parse(diagnosticReport(input)), {
    availability: { ...unavailable, logs: 'available' },
    build: { machine: 'la-cimbali-m29-select', pcb: '0.3', firmware: 'v0.1.4-2-g1234567', protocol: 4 },
    settings: {},
    health: {
      model: 'La Cimbali M29 Select', uptimeSeconds: 81, boilerFilling: true, boilerFillWarning: false,
      pumpActive: true,
      groups: [
        { enabled: true, extracting: true, noFlow: false, pulses: 92 },
        { enabled: true, extracting: false, noFlow: true, pulses: 0 },
      ],
      networkLink: 0, scaleLink: 4, scaleMonitorLost: false,
    },
    logs: { entries: [], omitted: 0 },
  });
});

test('report exports network apply status without exporting TLS diagnostic text', () => {
  const mqtt = { link: 'applying' as const, tlsIssue: 'private broker details' };
  const report: unknown = JSON.parse(diagnosticReport({ mqtt }));
  assert.deepStrictEqual(report, { availability: unavailable, settings: {}, health: { networkLink: 'applying' } });
});

test('report exports known log lines in order and drops unknown content without echoing it', () => {
  const time = '03:15:48';
  const lines = [
    { id: 1, time, source: 'MQTT', text: 'Setting mqtt://broker-user:broker-secret@private.broker dropped; machine busy' },
    { id: 2, time, source: 'BOILER', text: 'Boiler is not full; raw value: -412' },
    { id: 3, time, source: 'BOILER', text: 'Boiler is full; raw value: 412token-secret' },
    { id: 4, time, source: 'WIFI', text: 'Connected to shop-network using wifi-secret' },
    { id: 5, time, source: 'Other', text: 'lan-secret' },
    { id: 6, time, source: 'BREW', text: 'Dose 1: 400 pulses; saved\nBearer auth-secret' },
    { id: 7, time: 'time-secret', source: 'WIFI', text: 'Connected' },
    { id: 8, time, source: 'source-secret', text: 'Connected' },
    { id: 9, time, source: 'BLE', text: 'Advertising as BrewPilot-S27-AABBCCDDEEFF' },
    { id: 10, time, source: 'MQTT', text: 'Broker disconnected', extra: 'log-extra-secret' },
  ];
  const report: unknown = JSON.parse(diagnosticReport({ lines }));
  assert.deepStrictEqual(report, {
    availability: { ...unavailable, logs: 'available' },
    settings: {},
    health: {},
    logs: {
      entries: [
        { time, source: 'BOILER', text: 'Boiler is not full; raw value: -412' },
        { time, source: 'MQTT', text: 'Broker disconnected' },
      ],
      omitted: 8,
    },
  });
});

test('report marks missing sections', () => {
  assert.deepStrictEqual(JSON.parse(diagnosticReport({})), { availability: unavailable, settings: {}, health: {} });
});

test('report keeps numeric history without exporting free text, scale identity or lossy integers', () => {
  const sensitive = 'synthetic-secret';
  const cleaningInput: MachineSettings['cleaning'] & { extra: string } = {
    pumpMs: 10_000, pauseMs: 5000, cycles: 5, reminderEvery: 100, extra: sensitive,
  };
  const settingsInput: MachineSettings = {
    revision: 123, mode: 2, doseState: 'loaded', targets: [1, 2, 3, 4], names: [sensitive],
    cleaningState: 'ready', cleaning: cleaningInput, teaMs: 90,
    scale: { address: [0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF], addressType: 1, driver: 2 }, weighed: [],
  };
  const storageInput: NonNullable<MachineHealth['storage']> & { extra: string } = {
    used: 5, free: 10, total: 15, extra: sensitive,
  };
  const healthInput: MachineHealth = {
    firmware: sensitive, board: `0.3 ${sensitive}`, model: sensitive,
    uptimeSeconds: 61, boot: 2, freeHeap: 9999, minimumHeap: 5000, resetReason: 1,
    loopUs: 500, maxLoopUs: 1000, rssi: -74, storage: storageInput, probe: undefined,
    flow: [{ sampleMs: 9_007_199_254_740_993n, pulses: 20, lastEdgeMs: 11 }],
  };
  const countersInput: MachineCounters & { extra: string } = {
    reliable: true, groups: [[9_007_199_254_740_993n], [1n]], machine: [0n],
    sinceCleaning: [100n, 2n], reminders: [true, false], concurrent: false, extra: sensitive,
  };
  const eventInput: DiagnosticEvent & { detail: string } = {
    at: { boot: 2, uptimeSeconds: 59, unixSeconds: 0 }, code: 13, context: 2,
    measurement: -8, source: 4, severity: 1, firmware: sensitive, detail: sensitive,
  };
  const output = diagnosticReport({
    settings: settingsInput, health: healthInput, counters: countersInput, events: [eventInput],
  });
  assert.ok(!output.includes(sensitive));
  const { settings, controller, counters, events } = parseReport(output);
  assert.deepStrictEqual(settings, { doseMode: 2, doseState: 'loaded', targets: [1, 2, 3, 4], cleaningState: 'ready', backflushCycles: 5,
    pumpMs: 10_000, pauseMs: 5000, reminderEvery: 100, teaMs: 90, scaleDriver: 2 });
  assert.deepStrictEqual(controller.flow, [{ sampleMs: '9007199254740993', pulses: 20, lastEdgeMs: 11 }]);
  assert.deepStrictEqual(counters.groups, [['9007199254740993'], ['1']]);
  assert.deepStrictEqual(events, [{ boot: 2, uptimeSeconds: 59, code: 13, context: 2, measurement: -8, source: 4, severity: 1 }]);
});

test('report retains active contexts with cleared history and does not fill in missing totals', () => {
  const stamp: DiagnosticTotal['first'] & { extra: string } = {
    boot: 3, uptimeSeconds: 14, unixSeconds: 1_700_000_100, extra: 'stamp-secret',
  };
  const total: DiagnosticTotal & { extra: string } = {
    count: 2, active: 0, first: stamp, last: stamp, extra: 'total-secret',
  };
  const report = parseReport(diagnosticReport({ events: [], totals: [
    { count: 0, active: 64, first: stamp, last: stamp }, undefined, total,
  ] }));
  assert.deepStrictEqual(report.availability, { ...unavailable, events: 'available', totals: 'partial' });
  assert.deepStrictEqual(report.events, []);
  const safeStamp = { boot: 3, uptimeSeconds: 14, unixSeconds: 1_700_000_100 };
  assert.deepStrictEqual(report.totalsByCode, [
    { count: 0, activeContexts: 64 }, null, { count: 2, activeContexts: 0, first: safeStamp, last: safeStamp },
  ]);
});

test('additional audited log formats do not admit interpolated identifiers or trailing payloads', () => {
  const time = '01:32:47';
  const examples = [
    ['NVS', 'Removed unreadable record: DOSE_CFG'], ['NVS', 'Could not read record: SHOT_EPOCH'],
    ['NVS', 'Could not remove unreadable record: SHOT07'], ['SHOT', 'Removed stored shots with unreadable numbering'],
    ['NVS', 'Write not confirmed: T_M'], ['BOOT', 'Loop watchdog unavailable (-2); machine disabled'],
    ['OTA', 'Confirming new image FAILED (0x103)'], ['SHOT', 'Group 2: shot 214750 recorded, 31.1 s, 255 pulses'],
    ['HOT WATER', 'Duration NOT saved; left programming'], ['HOT WATER', 'Start dispensing'],
    ['HOT WATER', 'Stop dispensing'], ['HOT WATER', 'Entered programming; press the hot water key to start learning'],
    ['HW', 'Solenoid: Close Hot Water'], ['HW', 'Group 1: continuous held'],
    ['HW', 'Solenoid: Open Group Two'],
    ['BREW', 'Group 2: finished at 12000000000 ms; target: 100; difference: 11999999900'],
    ['BACKFLUSH', 'Group 2: pump phase 3 complete, starting pause'],
    ['BACKFLUSH', 'Group 1: pause complete, starting pump phase 2'], ['BREW', 'Group 1: canceled shot at 41 of 220 pulses'],
    ['BREW', 'Group 1: stopped continuous shot at 900 pulses'], ['BREW', 'Group 1: start continuous shot'],
    ['BREW', 'Group 1: start shot targeting 25000 ms'], ['BREW', 'Dose 4: 25000 ms; save not confirmed'],
    ['SCALE', 'Group 1: weight dose unavailable: scale not ready or saving a result'],
    ['BLE', 'BLE unavailable; continuing without it'],
  ].map(([source, text]) => ({ time, source, text }));
  const lines = [...examples,
    ...examples.map((line) => ({ ...line, text: `${line.text}\nsecret-ssid` })),
    { time, source: 'NVS', text: 'Removed unreadable record: secret-key' },
    { time, source: 'HW', text: 'LED: On secret-name' },
  ].map((line, id) => ({ ...line, id }));
  assert.deepStrictEqual(parseReport(diagnosticReport({ lines })).logs, { entries: examples, omitted: examples.length + 2 });
});
