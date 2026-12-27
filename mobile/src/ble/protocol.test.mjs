import test from 'node:test';
import assert from 'node:assert/strict';
import {
  decode,
  decodeNetwork,
  decodeNetworkConfig,
  decodeNetworkTlsIssue,
  defaultMqttPort,
  firmwareSupport,
  mqttPortDraft,
  networkPayload,
  saveNetwork,
  logReader,
  machineName,
  matchingNetworkPasswords,
  networkSettings,
  networkStatus,
} from '@/ble/protocol';

const network = {
  mode: 'plain',
  ssid: 'Café',
  wifiPassword: '',
  host: 'mqtt.local',
  port: '1883',
  username: '',
  mqttPassword: '',
};

test('network: UTF-8 fields, port order, nulls and byte limits', () => {
  assert.deepEqual(
    [...networkPayload(network)],
    [2, 91, 7, ...Buffer.from('Café\0\0mqtt.local\0\0\0')],
  );
  const max = {
    ssid: 'é'.repeat(16),
    wifiPassword: 'a'.repeat(63),
    host: `${'a'.repeat(63)}.${'b'.repeat(62)}.c`,
    port: '65535',
    username: 'u'.repeat(64),
    mqttPassword: 'p'.repeat(128),
  };
  assert.equal(networkPayload({ ...max, mode: 'plain' }).length, 423);
  for (const key of Object.keys(max)) {
    assert.throws(() => networkPayload({ ...max, mode: 'plain', [key]: max[key] + '1' }));
  }
  for (const invalid of [
    { ssid: '' },
    { ssid: 'a\0b' },
    { wifiPassword: '1234567' },
    { mqttPassword: 'p' },
    { port: '0' },
    { port: '1.5' },
    { host: '' },
    { host: 'mqtt://host' },
    { host: 'host:1883' },
    { host: 'a b' },
    { host: '192.168.0.256' },
  ])
    assert.throws(() => networkPayload({ ...network, ...invalid }));
});

test('network: kept passwords and the readable configuration', () => {
  assert.deepEqual(
    [...networkPayload({ ...network, username: 'u', wifiPassword: null, mqttPassword: null })],
    [2, 91, 7, ...Buffer.from('Café\0'), 0xff, 0, ...Buffer.from('mqtt.local\0u\0'), 0xff, 0],
  );
  assert.deepEqual(
    decodeNetworkConfig(Uint8Array.of(1, 2, 91, 7, ...Buffer.from('Café\0ha\0u\0'))),
    { port: 1883, ssid: 'Café', host: 'ha', username: 'u', tls: false, wifiPassword: false, mqttPassword: true },
  );
  assert.deepEqual(decodeNetworkConfig(Uint8Array.of(1, 0, 0, 0, 0, 0, 0)), {
    port: 0,
    ssid: '',
    host: '',
    username: '',
    tls: false,
    wifiPassword: false,
    mqttPassword: false,
  });
  for (const bytes of [
    [1, 0, 0, 0, 0, 0],
    [2, 0, 0, 0, 0, 0, 0],
    [1, 4, 0, 0, 0, 0, 0],
    [1, 0, 0, 0, 0, 0, 0, 0],
    [1, 0, 0, 0, 97, 0, 0, 98],
  ])
    assert.throws(() => decodeNetworkConfig(Uint8Array.from(bytes)));
});

test('network: provisioning sends only explicit plain or TLS payloads', () => {
  assert.deepEqual(
    [...networkPayload({ ...network, mode: 'wifi', mqttPassword: null, wifiPassword: null })],
    [2, 0, 0, ...Buffer.from('Café\0'), 0xff, 0, 0, 0, 0],
  );
  assert.deepEqual(
    [...networkPayload({ ...network, mode: 'plain' })],
    [2, 91, 7, ...Buffer.from('Café\0\0mqtt.local\0\0\0')],
  );
  assert.deepEqual(
    [...networkPayload({ ...network, mode: 'tls', port: '8883' })],
    [0x82, 179, 34, ...Buffer.from('Café\0\0mqtt.local\0\0\0')],
  );
  const wifi = decodeNetworkConfig(Uint8Array.of(1, 1, 0, 0, ...Buffer.from('Café\0\0\0')));
  const tls = decodeNetworkConfig(Uint8Array.of(0x82, 3, 179, 34, ...Buffer.from('Café\0mqtt.local\0u\0')));
  assert.deepEqual(tls, { port: 8883, ssid: 'Café', host: 'mqtt.local', username: 'u', tls: true, wifiPassword: true, mqttPassword: true });
  assert.equal(networkStatus(3, wifi), 'Wi-Fi connected');
  assert.equal(networkStatus(3, tls), 'MQTT connected');
  assert.equal(networkStatus(3), 'Connected');
  assert.equal(networkStatus(2, tls), 'Connecting to MQTT…');
  assert.throws(() => decodeNetworkConfig(Uint8Array.of(0x82, 0, 0, 0, 0, 0, 0)));

  const draft = { ...network, mode: 'tls', port: '08883', username: 'u' };
  assert.deepEqual(matchingNetworkPasswords(draft, tls), { wifiPassword: true, mqttPassword: true });
  assert.deepEqual(matchingNetworkPasswords(draft), { wifiPassword: false, mqttPassword: false });
  assert.deepEqual(matchingNetworkPasswords({ ...draft, ssid: 'other' }, tls), { wifiPassword: false, mqttPassword: true });
  for (const changed of [{ mode: 'plain' }, { mode: 'wifi' }, { port: '1883' }, { host: 'other' }, { username: 'v' }])
    assert.deepEqual(matchingNetworkPasswords({ ...draft, ...changed }, tls), { wifiPassword: true, mqttPassword: false });
});

test('network: switching transports follows the new default without changing custom ports', () => {
  for (const [oldMode, oldPort, mode, port] of [
    ['plain', '1883', 'tls', '8883'],
    ['tls', '8883', 'plain', '1883'],
    ['plain', '', 'tls', '8883'],
    ['plain', '2883', 'tls', '2883'],
    ['tls', '2883', 'plain', '2883'],
  ]) {
    const draftPort = mqttPortDraft(oldPort, oldMode) || defaultMqttPort(mode);
    assert.equal(draftPort, port);
    const draft = { ...network, mode, port: draftPort };
    const saved = { ...network, tls: oldMode === 'tls', port: Number(oldPort), mqttPassword: true };
    assert.equal(matchingNetworkPasswords(draft, saved).mqttPassword, oldMode === 'plain' && oldPort === port);
    const payload = networkPayload(draft);
    assert.equal(payload[1] | (payload[2] << 8), Number(port));
  }
});

test('network: TLS feedback distinguishes verification failures without changing the save reply', () => {
  assert.match(decodeNetworkTlsIssue(Uint8Array.of(1)), /clock/);
  assert.match(decodeNetworkTlsIssue(Uint8Array.of(2)), /expired/);
  assert.match(decodeNetworkTlsIssue(Uint8Array.of(3)), /hostname/);
  assert.match(decodeNetworkTlsIssue(Uint8Array.of(4)), /trust bundle/);
  for (const bytes of [[], [0], [9], [1, 1]])
    assert.equal(decodeNetworkTlsIssue(Uint8Array.from(bytes)), undefined);
  assert.deepEqual(decodeNetwork(Uint8Array.of(1, 42, 0, 2)), { id: 42, result: 0, link: 2 });
  assert.equal(networkStatus('applying'), 'Applying settings…');
});

test('network: sequential chunks, exact boundary, request rollover and delayed ack', async () => {
  const payload = networkPayload({ ...network, ssid: 'a', host: '10.0.0.1' });
  const previous = decodeNetwork(Uint8Array.of(1, 255, 0, 3));
  const ack = decodeNetwork(Uint8Array.of(1, 1, 1, 2));
  assert.deepEqual(ack, { id: 1, result: 1, link: 2 });
  for (const bytes of [
    [1, 0, 0],
    [2, 0, 0, 0],
    [1, 0, 4, 0],
    [1, 0, 0, 4],
  ])
    assert.throws(() => decodeNetwork(Uint8Array.from(bytes)));
  for (const data of [networkPayload(null), payload, networkPayload(network)]) {
    const packets = [];
    const replies = [previous, previous, ack];
    const reply = await saveNetwork(
      data,
      async () => replies.shift(),
      async (packet) => {
        assert.ok(packet.length <= 20);
        packets.push([...packet]);
      },
    );
    assert.equal(reply, ack);
    assert.deepEqual(
      packets.map((p) => p.slice(0, 3)),
      data.length > 17
        ? [
            [1, 1, 0],
            [1, 1, 129],
          ]
        : [[1, 1, 128]],
    );
    assert.deepEqual(
      packets.flatMap((p) => p.slice(3)),
      data.length === 1 ? [0] : [...data],
    );
  }
});

test('simultaneous extraction and paused cleaning, little-endian counts', () => {
  const frame = Uint8Array.of(2, 0xea, 3, 6, 1, 0, 4, 2, 1, 2, 2, 3, 0, 0, 0, 0, 5, 0, 1, 0);
  assert.deepEqual(decode(frame), {
    model: 'La Cimbali M29 Select',
    filling: false,
    boilerFillWarning: false,
    pump: true,
    tea: false,
    meters: true,
    programming: 'Group 1',
    uptime: 65541,
    groups: [
      {
        enabled: true,
        extracting: true,
        noFlow: false,
        taring: false,
        settling: false,
        button: 'Right double',
        cycle: 0,
        pulses: 513,
        target: 770,
      },
      {
        enabled: true,
        extracting: false,
        noFlow: false,
        taring: false,
        settling: false,
        button: 'Backflush',
        cycle: 4,
        pulses: 0,
        target: 0,
      },
    ],
  });
  assert.throws(() => decode(frame.slice(0, 19)));
  assert.throws(() => decode(frame.with(0, 3)));
  assert.throws(() => decode(frame.with(3, 8)));
  assert.ok(machineName.test('BrewPilot-S27-000102ABCDEF'));
  assert.ok(!machineName.test('BrewPilot-S27-000102ABCDE'));
});

test('full-cycle status carries both groups past the legacy ten-cycle limit', () => {
  const frame = Uint8Array.of(2, 0x60, 6, 6, 0, 11, 255, 2, 0, 0, 0, 0, 0, 0, 0, 0, 5, 0, 1, 0);
  assert.deepEqual(decode(frame).groups.map(({ cycle }) => cycle), [11, 255]);
  assert.throws(() => decode(frame.with(0, 1)));

});

test('status warning bits are independent of the programming target', () => {
  const frame = Uint8Array.of(2, 0xf9, 0, 1, 0xc2, 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
  const state = decode(frame);
  assert.equal(state.programming, 'Group 2');
  assert.equal(state.boilerFillWarning, true);
  assert.deepEqual(state.groups.map((g) => g.noFlow), [false, true]);
  assert.deepEqual(decode(frame.with(4, 0x22)).groups.map((g) => g.noFlow), [true, false]);
  assert.throws(() => decode(frame.with(4, 0x84)));
});

test('UART fragments survive CRLF and split UTF-8 without leaking across sessions', () => {
  const read = logReader();
  assert.deepEqual(read(Uint8Array.of(65, 195)), []);
  assert.deepEqual(read(Uint8Array.of(169, 13, 10, 66, 10, 67)), ['Aé', 'B']);
  assert.deepEqual(logReader()(Uint8Array.of(68, 10)), ['D']);
});

test('network: untouched saved passwords become the keep marker, edited ones are sent', () => {
  const draft = { ...network, username: 'u', wifiPassword: '', mqttPassword: '' };
  const kept = { wifiPassword: true, mqttPassword: true };
  assert.deepEqual(networkSettings(draft, kept).wifiPassword, null);
  assert.deepEqual(networkSettings(draft, kept).mqttPassword, null);
  assert.deepEqual(
    [...networkPayload(networkSettings(draft, kept))],
    [2, 91, 7, ...Buffer.from('Café\0'), 0xff, 0, ...Buffer.from('mqtt.local\0u\0'), 0xff, 0],
  );
  // Typed passwords win; a removed saved password is sent empty.
  const typed = networkSettings({ ...draft, wifiPassword: 'longenough' }, kept);
  assert.equal(typed.wifiPassword, 'longenough');
  assert.equal(networkSettings(draft, { wifiPassword: false, mqttPassword: true }).wifiPassword, '');
  // Without a username the MQTT password is dropped, not kept.
  assert.equal(networkSettings({ ...draft, username: '' }, kept).mqttPassword, '');
});

test('older firmware with the current update request can only be updated', () => {
  assert.equal(firmwareSupport(5), 'full');
  assert.equal(firmwareSupport(4), 'update-only');
  assert.equal(firmwareSupport(3), 'update-only');
  assert.equal(firmwareSupport(2), 'update-only');
  assert.equal(firmwareSupport(1), 'none');
  assert.equal(firmwareSupport(6), 'app-outdated');
});
