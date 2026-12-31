import { test } from 'vitest';
import { lostPasswords, networkStates, networkSummary } from '@/lib/network';
import { assert } from '@/test/assert';

const none = { ssid: '', wifiPassword: false, host: '', port: 0, tls: false, username: '', mqttPassword: false };
const wifiOnly = { ...none, ssid: 'Café', wifiPassword: true };
const both = { ...wifiOnly, host: 'mqtt.local', port: 8883, tls: true, username: 'u', mqttPassword: true };
type Draft = Parameters<typeof lostPasswords>[0];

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
  ] as const) {
    assert.deepStrictEqual(networkStates({ link, config }), { wifi, mqtt });
    assert.strictEqual(networkSummary({ link, config }), summary);
  }
});

test('a TLS problem is an MQTT error while Wi-Fi stays connected', () => {
  const status = { link: 2, config: both, tlsIssue: 'reason' };
  assert.deepStrictEqual(networkStates(status), { wifi: 'connected', mqtt: 'error' });
  assert.strictEqual(networkSummary(status), 'MQTT TLS problem');
});

test('unreadable settings leave open whether MQTT is used', () => {
  const states = [0, 1, 2, 3].map((link) => Object.values(networkStates({ link })));
  assert.deepStrictEqual(states, [['off', 'off'], ['connecting', 'unknown'], ['connected', 'connecting'], ['connected', 'unknown']]);
  assert.strictEqual(networkSummary({ link: 3 }), 'Wi-Fi connected');
});

test('a stored password that saving would delete is announced', () => {
  const draft: Draft = { mode: 'tls', ssid: 'Café', wifiPassword: '', host: 'mqtt.local', port: '8883', username: 'u', mqttPassword: '' };
  const lost = (change: Partial<Draft>, config = both) => lostPasswords({ ...draft, ...change }, config);
  assert.deepStrictEqual(lost({}), { wifiPassword: undefined, mqttPassword: undefined });
  const wifi = lost({ ssid: 'Cafe' }).wifiPassword;
  assert.exists(wifi);
  assert.match(wifi, /only if the network is open/);
  assert.strictEqual(lost({ ssid: 'Cafe' }).mqttPassword, undefined);
  for (const change of [{ host: 'other' }, { port: '8884' }, { username: 'v' }, { mode: 'plain' }] as const) {
    const message = lost(change).mqttPassword;
    assert.exists(message);
    assert.match(message, /Enter it again if/);
  }
  const noUsername = lost({ username: '' }).mqttPassword;
  assert.exists(noUsername);
  assert.match(noUsername, /Without a username/);
  // From plain to TLS the password stays, but not with another port.
  const plain = { ...both, tls: false, port: 1883 };
  assert.strictEqual(lost({ port: '1883' }, plain).mqttPassword, undefined);
  const plainMessage = lost({}, plain).mqttPassword;
  assert.exists(plainMessage);
  assert.match(plainMessage, /Enter it again if/);
  // Nothing to warn about: replaced, never stored, or the whole broker goes.
  assert.deepStrictEqual(lost({ ssid: 'Cafe', wifiPassword: 'x', host: 'other', mqttPassword: 'x' }),
    { wifiPassword: undefined, mqttPassword: undefined });
  assert.deepStrictEqual(lost({ ssid: 'Cafe' }, none), { wifiPassword: undefined, mqttPassword: undefined });
  assert.strictEqual(lost({ mode: 'wifi' }).mqttPassword, undefined);
});
