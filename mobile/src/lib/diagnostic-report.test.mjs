import assert from 'node:assert/strict';
import test from 'node:test';
import { diagnosticReport } from './diagnostic-report.ts';

test('report keeps diagnostic settings and live health without exporting credentials or identifiers', () => {
  const input = {
    board: {
      machine: 'la-cimbali-m29-select', pcb: '0.3', firmware: 'v0.1.4-2-g1234567', protocol: 2,
      name: 'BrewPilot-M29-AABBCCDDEEFF',
    },
    wash: { count: 5, error: 'raw server error' },
    dosing: {
      pulses: [0, 220, 400, 0], perLitre: [1950, 0], names: ['private drink name'],
    },
    balance: { mode: 1, targets: [250, 320, 400, 510], link: 4, monitorLost: false, scaleId: 'scale-id' },
    mqtt: {
      link: 0,
      config: {
        ssid: 'shop-network', host: 'private.broker', port: 8883, username: 'broker-user',
        wifiPassword: 'wifi-secret', mqttPassword: 'broker-secret', apiToken: 'lan-secret',
      },
    },
    snapshot: {
      model: 'La Cimbali M29 Select', uptime: 81, filling: true, boilerFillWarning: false, pump: true,
      groups: [
        { enabled: true, extracting: true, noFlow: false, pulses: 92, extra: 'group-secret' },
        { enabled: true, extracting: false, noFlow: true, pulses: 0 },
      ],
    },
    credentials: { bearer: 'auth-secret' },
    lines: [],
  };
  assert.deepEqual(JSON.parse(diagnosticReport(input)), {
    build: { machine: 'la-cimbali-m29-select', pcb: '0.3', firmware: 'v0.1.4-2-g1234567', protocol: 2 },
    settings: {
      backflushCycles: 5, dosePulses: [0, 220, 400, 0], pulsesPerLitre: [1950, 0],
      doseMode: 1, weightTargetsDecigrams: [250, 320, 400, 510],
    },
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

test('report exports known log lines in order and drops unknown content without echoing it', () => {
  const time = '03:15:48';
  const lines = [
    { time, source: 'MQTT', text: 'Setting mqtt://broker-user:broker-secret@private.broker dropped; machine busy' },
    { time, source: 'BOILER', text: 'Boiler is not full; raw value: -412' },
    { time, source: 'BOILER', text: 'Boiler is full; raw value: 412token-secret' },
    { time, source: 'WIFI', text: 'Connected to shop-network using wifi-secret' },
    { time, source: 'Other', text: 'lan-secret' },
    { time, source: 'BREW', text: 'Dose saved\nBearer auth-secret' },
    { time: 'time-secret', source: 'WIFI', text: 'Connected' },
    { time, source: 'source-secret', text: 'Connected' },
    { time, source: 'BLE', text: 'Advertising as BrewPilot-S27-AABBCCDDEEFF' },
    { time, source: 'MQTT', text: 'Broker disconnected', extra: 'log-extra-secret' },
  ];
  const report = JSON.parse(diagnosticReport({ lines }));
  assert.deepEqual(report, {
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

test('report leaves unavailable data out and ignores unused weight placeholders', () => {
  assert.deepEqual(JSON.parse(diagnosticReport({})), { settings: {}, health: {} });
  assert.deepEqual(JSON.parse(diagnosticReport({
    balance: { mode: 0, targets: [10, 10, 10, 10], link: 0 },
    mqtt: { link: null },
  })), { settings: { doseMode: 0 }, health: { networkLink: null, scaleLink: 0 } });
});
