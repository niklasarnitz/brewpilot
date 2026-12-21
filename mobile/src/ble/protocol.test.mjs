import test from 'node:test';
import assert from 'node:assert/strict';
import {
  decode,
  decodeBackflush,
  decodeNetwork,
  decodeNetworkConfig,
  decodeNetworkTlsIssue,
  defaultMqttPort,
  mqttPortDraft,
  networkPayload,
  saveNetwork,
  logReader,
  machineName,
  saveCycles,
  decodeScale,
  capabilities,
  compatibility,
  matchingNetworkPasswords,
  networkSettings,
  networkStatus,
  telemetry,
  scaleMonitor,
  scaleActivity,
  withScalePhase,
  scalePacket,
  programPacket,
} from './protocol.ts';

const network = {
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
    [1, 91, 7, ...Buffer.from('Café\0\0mqtt.local\0\0\0')],
  );
  const max = {
    ssid: 'é'.repeat(16),
    wifiPassword: 'a'.repeat(63),
    host: `${'a'.repeat(63)}.${'b'.repeat(62)}.c`,
    port: '65535',
    username: 'u'.repeat(64),
    mqttPassword: 'p'.repeat(128),
  };
  assert.equal(networkPayload(max).length, 423);
  for (const key of Object.keys(max)) {
    assert.throws(() => networkPayload({ ...max, [key]: max[key] + '1' }));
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
    [1, 91, 7, ...Buffer.from('Café\0'), 0xff, 0, ...Buffer.from('mqtt.local\0u\0'), 0xff, 0],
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

test('network: Wi-Fi-only, explicit plain and TLS payloads preserve wire compatibility', () => {
  assert.deepEqual(
    [...networkPayload({ ...network, mode: 'wifi', mqttPassword: null, wifiPassword: null })],
    [1, 0, 0, ...Buffer.from('Café\0'), 0xff, 0, 0, 0, 0],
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

test('scale: only notifications restore live weight after a monitor failure', async (t) => {
  t.mock.timers.enable({ apis: ['setTimeout'] });
  const ready = decodeScale(Uint8Array.of(1, 0, 0, 1, 3, 0, 180, 0, 104, 1, 240, 0, 224, 1, 98, 1, 0, 0));
  let status;
  const monitor = scaleMonitor(ready, (s) => { status = s; }, async () => ({ ...ready, id: 3 }));
  t.mock.timers.tick(1400);
  monitor.saved({ ...ready, grams: 90 });
  assert.equal(status.grams, 35.4);
  t.mock.timers.tick(100);
  assert.equal(status.monitorLost, true);
  assert.equal(status.link, 3);
  monitor.saved({ ...ready, id: 1 });
  assert.equal(status.id, 1);
  assert.equal(status.grams, null);
  monitor.update({ ...ready, id: 1, link: 4, grams: null });
  assert.equal(status.monitorLost, false);
  assert.equal(status.link, 4);
  monitor.update({ ...ready, id: 1 });
  monitor.saved({ ...ready, id: 2, mode: 0, link: 0, grams: null });
  await monitor.update({ ...ready, id: 1 });
  assert.equal(status.mode, 0);
  assert.equal(status.link, 0);
  assert.equal(status.grams, null);
  monitor.update();
  monitor.update(ready);
  assert.equal(status.monitorLost, true);
  assert.equal(status.grams, null);
  await monitor.update({ ...ready, id: 3 });
  monitor.remove();
  t.mock.timers.tick(1600);
  assert.equal(status.grams, 35.4);
});

test('scale: confirm Home Assistant changes with an unchanged ID including zero', async (t) => {
  t.mock.timers.enable({ apis: ['setTimeout'] });
  for (const id of [0, 42]) {
    const initial = decodeScale(Uint8Array.of(1, id, 0, 0, 0, 0, 180, 0, 104, 1, 240, 0, 224, 1, 0, 0, 0, 0));
    let device = { ...initial, mode: 1, link: 3, grams: 20 };
    let current;
    const read = t.mock.fn(async () => device);
    const monitor = scaleMonitor(initial, (s) => { current = s; }, read);
    await monitor.update({ ...device, grams: 15 });
    assert.equal(current.grams, 20);
    assert.equal(current.mode, 1);
    const previous = device;
    device = { ...device, targets: [180, 355, 240, 480] };
    await monitor.update(device);
    assert.deepEqual(current.targets, device.targets);
    await monitor.update({ ...device, grams: 25 });
    assert.equal(read.mock.callCount(), 2);
    t.mock.timers.tick(1000);
    assert.equal(await monitor.update(previous), undefined);
    assert.equal(current.grams, 25);
    t.mock.timers.tick(500);
    assert.equal(current.monitorLost, true);
    monitor.remove();
  }
});

test('scale: delayed notifications cannot undo a save across ID rollover or extend freshness', async (t) => {
  t.mock.timers.enable({ apis: ['setTimeout'] });
  const ready = decodeScale(Uint8Array.of(1, 255, 0, 1, 3, 0, 180, 0, 104, 1, 240, 0, 224, 1, 98, 1, 0, 0));
  let status;
  let device = { ...ready, id: 1, mode: 0, link: 0, grams: null };
  const monitor = scaleMonitor(ready, (s) => { status = s; }, async () => device);
  await monitor.update(device);
  t.mock.timers.tick(1000);
  await monitor.update(ready);
  assert.equal(status.mode, 0);
  t.mock.timers.tick(500);
  assert.equal(status.monitorLost, true);
  device = { ...ready, id: 200 };
  await monitor.update(device);
  assert.equal(status.id, 200);
  assert.equal(status.grams, 35.4);
  assert.equal(status.monitorLost, false);
  device = { ...ready, id: 1 };
  const checking = monitor.update(device);
  monitor.saved({ ...ready, id: 45, mode: 0, link: 0, grams: null });
  await checking;
  assert.equal(status.id, 45);
  const pending = monitor.update(device);
  monitor.remove();
  await pending;
  assert.equal(status.id, 45);
});

test('scale: a stalled confirmation cannot block recovery or restore obsolete targets', async (t) => {
  t.mock.timers.enable({ apis: ['setTimeout'] });
  const initial = decodeScale(Uint8Array.of(1, 1, 0, 1, 3, 0, 180, 0, 104, 1, 240, 0, 224, 1, 98, 1, 0, 0));
  const next = { ...initial, id: 200 };
  let status, finish;
  const stalled = new Promise((resolve) => { finish = resolve; });
  let reply = stalled;
  const monitor = scaleMonitor(initial, (s) => { status = s; }, () => reply);
  const pending = monitor.update(next);
  t.mock.timers.tick(1500);
  assert.equal(status.monitorLost, true);
  reply = Promise.resolve(next);
  await monitor.update(next);
  assert.equal(status.id, 200);
  const reused = { ...initial, targets: [220, 360, 240, 480] };
  monitor.saved(reused);
  finish(next);
  await pending;
  t.mock.timers.tick(1000);
  await monitor.update(initial);
  assert.deepEqual(status.targets, reused.targets);
  t.mock.timers.tick(500);
  assert.equal(status.monitorLost, true);
  monitor.remove();
});

test('scale: signed weight only when ready, targets in panel order, modes 0 and 1', () => {
  const frame = Uint8Array.of(1, 42, 0, 1, 3, 0, 10, 0, 104, 1, 200, 0, 232, 3, 243, 255, 255, 255);
  const status = decodeScale(frame);
  assert.equal(status.grams, -1.3);
  assert.equal(decodeScale(frame.with(4, 4)).grams, null);
  assert.deepEqual(status.targets, [10, 360, 200, 1000]);
  assert.deepEqual(
    [...scalePacket(43, 1, status.targets)],
    [1, 43, 1, 10, 0, 104, 1, 200, 0, 232, 3],
  );
  assert.equal(decodeScale(frame.with(3, 0)).mode, 0);
  assert.throws(() => decodeScale(frame.slice(0, 17)));
  // Program by weight (mode 2) became a one-time session reported in byte 5. A machine on
  // older firmware saved in mode 2 still decodes, as volumetric.
  assert.equal(decodeScale(frame.with(3, 2)).mode, 0);
  assert.deepEqual(decodeScale(frame.with(3, 2)).targets, status.targets);
  assert.throws(() => decodeScale(frame.with(3, 3)));
  assert.equal(status.programState, 'idle');
  assert.equal(decodeScale(frame.with(5, 2)).programState, 'armed');
  assert.equal(decodeScale(frame.with(5, 6)).programState, 'failed');
  assert.throws(() => decodeScale(frame.with(5, 7)));
  assert.throws(() => scalePacket(44, 2, status.targets));
  assert.throws(() => scalePacket(44, -1, status.targets));
  assert.throws(() => scalePacket(1, 1, [9, 360, 200, 1000]));
  assert.throws(() => scalePacket(1, 1, [10, 360, 200, 1001]));
});

test('program: commands share the scale write, only arm carries a target', () => {
  assert.deepEqual([...programPacket(7, 'open')], [2, 7, 1, 0, 0, 0, 0, 0, 0, 0, 0]);
  assert.deepEqual([...programPacket(8, 'arm', 361)], [2, 8, 2, 105, 1, 0, 0, 0, 0, 0, 0]);
  assert.deepEqual([...programPacket(255, 'cancel')], [2, 255, 0, 0, 0, 0, 0, 0, 0, 0, 0]);
  assert.throws(() => programPacket(0, 'open'));
  assert.throws(() => programPacket(9, 'arm', 9));
  assert.throws(() => programPacket(9, 'arm', 1001));
  assert.throws(() => programPacket(9, 'open', 360));
  assert.throws(() => programPacket(9, 'start'));
});

test('backflush waits for the matching commit, skipping ID zero after wrap', async () => {
  const replies = [
    [1, 255, 5, 0],
    [1, 255, 5, 0],
    [1, 1, 10, 0],
  ];
  const writes = [];
  const result = await saveCycles(
    10,
    async () => decodeBackflush(Uint8Array.from(replies.shift())),
    async (bytes) => writes.push([...bytes]),
  );
  assert.deepEqual(writes, [[1, 1, 10]]);
  assert.deepEqual(result, { id: 1, count: 10, result: 0 });
});

test('rejected writes preserve the committed value and malformed settings fail closed', async () => {
  for (const code of [1, 2, 3]) {
    const replies = [
      [1, 0, 5, 0],
      [1, 1, 5, code],
    ];
    const result = await saveCycles(
      1,
      async () => decodeBackflush(Uint8Array.from(replies.shift())),
      async () => {},
    );
    assert.deepEqual(result, { id: 1, count: 5, result: code });
  }
  for (const value of [
    [1, 1, 3],
    [2, 1, 3, 0],
    [1, 1, 0, 0],
    [1, 1, 11, 0],
    [1, 1, 5, 4],
  ])
    assert.throws(() => decodeBackflush(Uint8Array.from(value)));
});

test('a reserved dose or continuous button before water starts means taring', () => {
  const frame = Uint8Array.of(1, 96, 0, 4, 0, 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
  assert.deepEqual(
    decode(frame).groups.map((g) => g.taring),
    [true, true],
  );
  assert.deepEqual(
    decode(frame.with(1, 32).with(2, 7)).groups.map((g) => g.taring),
    [false, false],
  );
});

test('scale: optional activity identifies the owner and distinguishes settling from tare', () => {
  const frame = Uint8Array.of(1, 96, 7, 4, 0, 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
  const state = decode(frame);
  const legacy = Uint8Array.of(1, 0, 0, 0, 3, 0, 180, 0, 104, 1, 240, 0, 224, 1, 0, 0, 0, 0);
  const activity = (owner, phase) => decodeScale(Uint8Array.of(...legacy, owner, phase));
  assert.equal(activity(0, 0).phase, 'idle');
  assert.equal(activity(1, 2).phase, 'running');
  assert.equal(withScalePhase(state, activity(2, 1)).groups[1].taring, true);
  const result = withScalePhase(state, activity(2, 3));
  assert.deepEqual(result.groups.map((g) => [g.taring, g.settling]), [[false, false], [false, true]]);
  const bothReserved = decode(frame.with(2, 0));
  assert.deepEqual(withScalePhase(bothReserved, activity(1, 1)).groups.map((g) => g.taring), [true, true]);
  assert.deepEqual(withScalePhase(bothReserved, activity(2, 3)).groups.map((g) => [g.taring, g.settling]),
    [[true, false], [false, true]]);
  assert.equal(withScalePhase(state, decodeScale(legacy.with(5, 4))).groups[1].settling, true);
  assert.equal(withScalePhase(state, decodeScale(legacy), { calibration: 'settling', group: 2 }).groups[1].settling, true);
  for (const [owner, phase] of [[0, 2], [1, 0], [3, 1], [1, 4]]) assert.throws(() => activity(owner, phase));
});

test('v1: simultaneous extraction and paused cleaning, little-endian counts', () => {
  const frame = Uint8Array.of(1, 0xea, 3, 6, 1, 0, 4, 2, 1, 2, 2, 3, 0, 0, 0, 0, 5, 0, 1, 0);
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
  assert.equal(decode(frame.with(6, 10)).groups[1].cycle, 10);
  assert.throws(() => decode(frame.with(5, 11)));
  assert.ok(machineName.test('BrewPilot-S27-000102ABCDEF'));
  assert.ok(!machineName.test('BrewPilot-S27-000102ABCDE'));
});

test('full-cycle status carries both groups past the legacy ten-cycle limit', () => {
  const v1 = Uint8Array.of(1, 0x60, 6, 6, 0, 10, 10, 2, 0, 0, 0, 0, 0, 0, 0, 0, 5, 0, 1, 0);
  const v2 = v1.with(0, 2);
  assert.deepEqual(decode(v2), decode(v1));
  assert.deepEqual(decode(v2.with(5, 11).with(6, 255)).groups.map(({ cycle }) => cycle), [11, 255]);
  assert.throws(() => decode(v1.with(6, 255)));

  const full = { uuid: '6E400012-B5A3-F393-E0A9-E50E24DCCA9E', isReadable: true, isNotifiable: true };
  const legacy = { ...full, uuid: telemetry };
  assert.equal(capabilities([legacy, full], 3).statusFeed, full.uuid.toLowerCase());
  assert.equal(capabilities([legacy, { ...full, isNotifiable: false }], 3).statusFeed, telemetry);
  assert.equal(capabilities([legacy], 3).statusFeed, telemetry);
});

test('status warning bits are independent of the programming target', () => {
  const frame = Uint8Array.of(1, 0xf9, 0, 1, 0xc2, 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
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

test('compatibility: older machines can be updated, newer ones need a newer app', () => {
  assert.equal(compatibility(1), 'machine-older');
  assert.equal(compatibility(2), 'machine-older');
  assert.equal(compatibility(3), 'current');
  assert.equal(compatibility(4), 'app-older');
});

test('scale status v2 distinguishes timed dosing and reports unset weights', () => {
  const timed = Uint8Array.of(2, 18, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
  assert.equal(decodeScale(timed).mode, 2);
  assert.deepEqual(decodeScale(timed).targets, [0, 0, 0, 0]);
  assert.throws(() => decodeScale(timed.with(6, 180)));
  assert.throws(() => decodeScale(timed.with(0, 1)));
  const weight = timed.with(3, 1).with(8, 180);
  assert.deepEqual(decodeScale(weight).targets, [0, 180, 0, 0]);
  assert.deepEqual([...scalePacket(19, 1, decodeScale(weight).targets)], [1, 19, 1, 0, 0, 180, 0, 0, 0, 0, 0]);
  assert.throws(() => decodeScale(weight.with(6, 9)));
  assert.throws(() => scalePacket(19, 2, [0, 0, 0, 0]));
});

test('program by weight is offered from protocol 2 on; older firmware keeps its scale settings', () => {
  const scale = {
    uuid: '6e400007-b5a3-f393-e0a9-e50e24dcca9e', isReadable: true, isWritableWithResponse: true,
    isWritableWithoutResponse: false, isNotifiable: true,
  };
  const info = { ...scale, uuid: '6e400005-b5a3-f393-e0a9-e50e24dcca9e' };
  assert.equal(capabilities([scale, info], 2).scaleFeed, scale.uuid);
  assert.equal(capabilities([scale, info, { ...scale, uuid: scaleActivity }], 2).scaleFeed, scaleActivity);
  assert.equal(capabilities([scale, info], 2).program, true);
  assert.equal(capabilities([scale, info], 1).program, false);
  assert.equal(capabilities([scale, info], 1).scale, true);
  // Builds from before the info record are older still.
  assert.equal(capabilities([scale]).program, false);
  assert.equal(capabilities([info], 2).program, false);
});

test('network: untouched saved passwords become the keep marker, edited ones are sent', () => {
  const draft = { ...network, username: 'u', wifiPassword: '', mqttPassword: '' };
  const kept = { wifiPassword: true, mqttPassword: true };
  assert.deepEqual(networkSettings(draft, kept).wifiPassword, null);
  assert.deepEqual(networkSettings(draft, kept).mqttPassword, null);
  assert.deepEqual(
    [...networkPayload(networkSettings(draft, kept))],
    [1, 91, 7, ...Buffer.from('Café\0'), 0xff, 0, ...Buffer.from('mqtt.local\0u\0'), 0xff, 0],
  );
  // Typed passwords win; a removed saved password is sent empty.
  const typed = networkSettings({ ...draft, wifiPassword: 'longenough' }, kept);
  assert.equal(typed.wifiPassword, 'longenough');
  assert.equal(networkSettings(draft, { wifiPassword: false, mqttPassword: true }).wifiPassword, '');
  // Without a username the MQTT password is dropped, not kept.
  assert.equal(networkSettings({ ...draft, username: '' }, kept).mqttPassword, '');
});
