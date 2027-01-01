import assert from 'node:assert/strict';
import test from 'node:test';
import { lostPasswords, networkStates, networkSummary } from '@/lib/network';

const none = { ssid: '', wifiPassword: false, host: '', port: 0, tls: false, username: '', mqttPassword: false };
const wifiOnly = { ...none, ssid: 'Café', wifiPassword: true };
const both = { ...wifiOnly, host: 'mqtt.local', port: 8883, tls: true, username: 'u', mqttPassword: true };

test('Wi-Fi and MQTT each get their own state from the one the machine reports', () => {
  for (const [link, config, wifi, mqtt, summary] of [
    [0, none, 'off', 'off', 'Off'],
    [1, wifiOnly, 'connecting', 'off', 'Connecting to Wi-Fi…'],
    [3, wifiOnly, 'connected', 'off', 'Wi-Fi connected'],
    [1, both, 'connecting', 'waiting', 'Connecting to Wi-Fi…'],
    [2, both, 'connected', 'connecting', 'Connecting to MQTT…'],
    [3, both, 'connected', 'connected', 'MQTT connected'],
    // A firmware update holds the connection.
    [0, both, 'paused', 'paused', 'Paused'],
    ['applying', both, 'applying', 'applying', 'Applying…'],
    ['applying', wifiOnly, 'applying', 'off', 'Applying…'],
    // Just forgotten, the machine still reports the change as pending.
    [1, none, 'off', 'off', 'Off'],
    [null, both, 'unknown', 'unknown', 'Status unavailable'],
  ]) {
    assert.deepEqual(networkStates({ link, config }), { wifi, mqtt });
    assert.equal(networkSummary({ link, config }), summary);
  }
});

test('a TLS problem is an MQTT error while Wi-Fi stays connected', () => {
  const status = { link: 2, config: both, tlsIssue: 'reason' };
  assert.deepEqual(networkStates(status), { wifi: 'connected', mqtt: 'error' });
  assert.equal(networkSummary(status), 'MQTT TLS problem');
});

test('unreadable settings leave open whether MQTT is used', () => {
  const states = [0, 1, 2, 3].map((link) => Object.values(networkStates({ link })));
  assert.deepEqual(states, [['off', 'off'], ['connecting', 'unknown'], ['connected', 'connecting'], ['connected', 'unknown']]);
  assert.equal(networkSummary({ link: 3 }), 'Wi-Fi connected');
});

test('a stored password that saving would delete is announced', () => {
  const draft = { mode: 'tls', ssid: 'Café', wifiPassword: '', host: 'mqtt.local', port: '8883', username: 'u', mqttPassword: '' };
  const lost = (change, config = both) => lostPasswords({ ...draft, ...change }, config);
  assert.deepEqual(lost({}), { wifiPassword: undefined, mqttPassword: undefined });
  assert.match(lost({ ssid: 'Cafe' }).wifiPassword, /only if the network is open/);
  assert.equal(lost({ ssid: 'Cafe' }).mqttPassword, undefined);
  for (const change of [{ host: 'other' }, { port: '8884' }, { username: 'v' }, { mode: 'plain' }])
    assert.match(lost(change).mqttPassword, /Enter it again if/);
  assert.match(lost({ username: '' }).mqttPassword, /Without a username/);
  // From plain to TLS the password stays, but not with another port.
  const plain = { ...both, tls: false, port: 1883 };
  assert.equal(lost({ port: '1883' }, plain).mqttPassword, undefined);
  assert.match(lost({}, plain).mqttPassword, /Enter it again if/);
  // Nothing to warn about: replaced, never stored, or the whole broker goes.
  assert.deepEqual(lost({ ssid: 'Cafe', wifiPassword: 'x', host: 'other', mqttPassword: 'x' }),
    { wifiPassword: undefined, mqttPassword: undefined });
  assert.deepEqual(lost({ ssid: 'Cafe' }, none), { wifiPassword: undefined, mqttPassword: undefined });
  assert.equal(lost({ mode: 'wifi' }).mqttPassword, undefined);
});
