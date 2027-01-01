import { fromByteArray, toByteArray } from 'base64-js';
import type { Dispatch, SetStateAction } from 'react';
import type { Device } from 'react-native-ble-plx';
import { decodeNetwork, decodeNetworkConfig, decodeNetworkTlsIssue,
  network, networkConfig, networkTlsIssue, saveNetwork, service } from '@/ble/protocol';

export type NetworkStatus = {
  config?: ReturnType<typeof decodeNetworkConfig>;
  // A failed read leaves settings unknown; the UI must not replace them.
  configFailed: boolean;
  link: 'applying' | number | null;
  reload: () => Promise<void>;
  save: (payload: Uint8Array) => Promise<string>; // Empty once saved and read back, otherwise what went wrong.
  tlsIssue?: string;
  // Retain the form across reconnects, but do not use the previous connection's endpoints.
  unavailable?: 'missing' | 'reading';
};

const notConfirmed = 'Save not confirmed. Check Bluetooth pairing and reconnect.';

export function watchNetwork(
  device: Pick<Device, 'readCharacteristicForService' | 'writeCharacteristicWithResponseForService'>,
  signal: AbortSignal,
  enqueue: <T>(job: () => Promise<T>) => Promise<T>,
  writing: () => boolean,
  publish: Dispatch<SetStateAction<NetworkStatus | null | undefined>>,
) {
  let config: NetworkStatus['config'];
  let configFailed = false;
  let timer: ReturnType<typeof setTimeout>;
  if (signal.aborted) return;
  signal.addEventListener('abort', () => clearTimeout(timer), { once: true });

  // Ends early on a disconnect.
  function pause(ms: number) {
    return new Promise<void>((resolve) => {
      if (signal.aborted) { resolve(); return; }
      const wait = setTimeout(resolve, ms);
      signal.addEventListener('abort', () => { clearTimeout(wait); resolve(); }, { once: true });
    });
  }
  async function loadConfig(attempts = 3) {
    for (let i = 0; i < attempts && !signal.aborted; i++) {
      try {
        const data = await device.readCharacteristicForService(service, networkConfig);
        config = decodeNetworkConfig(toByteArray(data.value ?? ''));
        configFailed = false;
        return;
      } catch {
        if (i < attempts - 1) await pause(500);
      }
    }
    if (signal.aborted) return;
    config = undefined;
    configFailed = true;
  }
  async function read() {
    signal.throwIfAborted();
    const data = await device.readCharacteristicForService(service, network);
    signal.throwIfAborted();
    return decodeNetwork(toByteArray(data.value ?? ''));
  }
  async function write(packet: Uint8Array) {
    signal.throwIfAborted();
    await device.writeCharacteristicWithResponseForService(service, network, fromByteArray(packet));
  }
  async function readTlsIssue() {
    try {
      const data = await device.readCharacteristicForService(service, networkTlsIssue);
      return decodeNetworkTlsIssue(toByteArray(data.value ?? ''));
    } catch {
      return undefined; // An optional diagnostic read must not hide the normal link status.
    }
  }
  async function poll() {
    if (signal.aborted) return;
    if (!writing()) {
      const link = await read().then((status) => status.link, () => null);
      if (signal.aborted) return;
      const tlsIssue = link === 2 && !writing() ? await readTlsIssue() : undefined;
      if (signal.aborted) return;
      if (!writing())
        publish({ link, tlsIssue, config, configFailed, reload, save });
    }
    timer = setTimeout(() => void poll(), 3000);
  }
  // Use the same queue as commands, OTA and saves, so a reload can't overlap a save.
  const reload = () => enqueue(async () => {
    await loadConfig(1);
    if (!signal.aborted) publish((previous) => previous && { ...previous, config, configFailed });
  });
  async function save(payload: Uint8Array) {
    try {
      return await enqueue(async () => {
        const reply = await saveNetwork(payload, read, write).catch(() => undefined);
        // Without an answer the next poll tells the link.
        const refused = reply ? reply.link : null;
        const link = reply?.result === 0 ? 'applying' : refused;
        if (!signal.aborted) publish((previous) => previous && { ...previous, link, tlsIssue: undefined });
        // Also after a failure: the machine may have stored the change anyway, or does so a moment later.
        if (!reply) await pause(500);
        await loadConfig();
        if (!signal.aborted) publish({ link, config, configFailed, reload, save });
        if (!reply) return notConfirmed;
        if (reply.result === 0 && (signal.aborted || configFailed))
          return 'The machine accepted the change, but the settings could not be read back. Check them before you save again.';
        return [
          '',
          'Wait until the machine is idle.',
          'Machine could not save. Try again.',
          'Check the Wi-Fi and MQTT settings.',
        ][reply.result];
      });
    } catch {
      return notConfirmed;
    }
  }
  void loadConfig().then(poll);
}
