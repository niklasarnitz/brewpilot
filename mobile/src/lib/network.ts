import { type decodeNetworkConfig, matchingNetworkPasswords, type NetworkSettings } from '@/ble/protocol';

type Config = ReturnType<typeof decodeNetworkConfig>;
type Status = Readonly<{ config?: Config; link: 'applying' | number | null; tlsIssue?: string }>;
export type NetworkState = 'applying' | 'connected' | 'connecting' | 'error' | 'off' | 'paused' | 'unknown' | 'waiting';

export const networkStateText: Record<NetworkState, string> = {
  unknown: 'Status unavailable',
  off: 'Off',
  paused: 'Paused',
  applying: 'Applying…',
  connecting: 'Connecting…',
  waiting: 'Waiting for Wi-Fi',
  error: 'TLS problem',
  connected: 'Connected',
};

function wifiState({ link, config }: Status): NetworkState {
  if (link === null) return 'unknown';
  if (config && !config.ssid) return 'off';
  if (link === 'applying') return 'applying';
  // With a stored network, 0 means that a firmware update holds the connection.
  if (link === 0) return config ? 'paused' : 'off';
  return link === 1 ? 'connecting' : 'connected';
}

function mqttState({ link, config, tlsIssue }: Status): NetworkState {
  if (link === null) return 'unknown';
  if (config && !config.port) return 'off';
  if (link === 'applying') return 'applying';
  if (link === 0) return config ? 'paused' : 'off';
  if (link === 2) return tlsIssue ? 'error' : 'connecting';
  // Without the settings, 1 and 3 don't tell whether MQTT is used.
  if (!config) return 'unknown';
  return link === 1 ? 'waiting' : 'connected';
}

// The machine reports one state for both. It gives no reason if Wi-Fi or a broker without a TLS problem stays offline.
export function networkStates(status: Status) {
  return { wifi: wifiState(status), mqtt: mqttState(status) };
}

// Both states in one line: MQTT once Wi-Fi is connected, if it is used.
export function networkSummary(status: Status) {
  const { wifi, mqtt } = networkStates(status);
  const broker = wifi === 'connected' && mqtt !== 'off' && mqtt !== 'unknown';
  const name = broker ? 'MQTT' : 'Wi-Fi';
  const state = broker ? mqtt : wifi;
  if (state === 'connected') return `${name} connected`;
  if (state === 'connecting') return `Connecting to ${name}…`;
  return state === 'error' ? 'MQTT TLS problem' : networkStateText[state];
}

type Draft = Pick<NetworkSettings, 'host' | 'mode' | 'port' | 'ssid' | 'username'>
  & Readonly<{ mqttPassword: string; wifiPassword: string }>;

// Warns before saving deletes a stored password that was not replaced.
export function lostPasswords(draft: Draft, config?: Config) {
  const kept = matchingNetworkPasswords(draft, config);
  const lost = (key: 'mqttPassword' | 'wifiPassword') => !!config?.[key] && !kept[key] && !draft[key];
  const mqtt = draft.username
    ? 'The MQTT connection changed. Saving deletes the old password. Enter it again if the broker needs one.'
    : 'Without a username, saving deletes the stored password.';
  return {
    wifiPassword: lost('wifiPassword')
      ? 'Another network: saving deletes the old password. Leave this empty only if the network is open.' : undefined,
    mqttPassword: draft.mode !== 'wifi' && lost('mqttPassword') ? mqtt : undefined,
  };
}
