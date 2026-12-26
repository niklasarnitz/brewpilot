import { toByteArray } from 'base64-js';
import type { BleManager, Characteristic, Device, State, Subscription } from 'react-native-ble-plx';
import type { bleInstall } from '../lib/ble-install.ts';
import type { machineCommands } from '../lib/machine-commands.ts';
import { bleAdvertisedId, gattAuthorizationRejected, hardwareId, pairingRejected } from '../lib/machine-identity.ts';
import { decodeInfo, verifyImage, type Board, type Release } from './firmware.ts';
import { commandCharacteristic, openBleCommands } from './machine-commands.ts';
import { decodeScaleActivity } from './machine-settings.ts';
import { firmwareControl, firmwareData, uploadFirmware, type UpdateProgress } from './ota.ts';
import {
  decode,
  firmwareSupport,
  infoId,
  logReader,
  logs,
  network,
  networkConfig,
  scaleActivity,
  service,
  telemetry,
  type Snapshot,
} from './protocol.ts';
import { watchNetwork } from './watch-network.ts';

// Firmware lines read "[SOURCE] [task] message" (src/Log.cpp).
export type LogLine = { time: string; source: string; text: string };
const logFormat = /^\[([^\]]+)\] \[[^\]]*\] (.*)$/;
const pairingFailed = 'Bluetooth pairing did not complete. Reconnect and accept the pairing prompt.';

export type ConnectedBoard = Board & {
  name: string;
  updateOnly?: true;
  install?: (release: Release) => Promise<void>;
};

type Options = {
  selection?: { id: string }; // Without one, only scan.
  platform: { android: boolean; allowed: () => Promise<boolean>; manager: () => BleManager };
  router?: ReturnType<typeof machineCommands>;
  installation: ReturnType<typeof bleInstall>;
  knownName: (id: string) => string | undefined;
  on: {
    scanning: () => void; // Every second while looking for any machine.
    seen: (id: string, name: string) => void;
    hasLogs: (available: boolean) => void;
    ready: (board: ConnectedBoard) => void; // Before the first status.
    updateOnly: (board: ConnectedBoard) => void; // Older firmware. No status follows.
    status: (state: Snapshot, name: string) => void;
    activity: (data: ReturnType<typeof decodeScaleActivity>) => void;
    activityLost: () => void;
    lines: (lines: LogLine[]) => void;
    network: Parameters<typeof watchNetwork>[4];
    installing: (progress?: UpdateProgress & { version: string }) => void;
    notice: (message: string) => void;
    // The attempt is over. The receiver must abort its signal.
    failed: (message: string, how: { retry: boolean; installed: boolean }) => void;
  };
};

// One Bluetooth attempt: scan, connect, check the machine, then stream until the signal aborts.
export function connectMachine(signal: AbortSignal, options: Options) {
  const { selection, platform, router, installation, knownName, on } = options;
  let active = true;
  let ready = false;
  let scanning = false;
  let ble: BleManager | undefined;
  let connecting: Device | undefined;
  const subscriptions: Subscription[] = [];
  let timer: ReturnType<typeof setTimeout>;
  let activityTimer: ReturnType<typeof setTimeout>;
  let discoveryTimer: ReturnType<typeof setInterval>;
  let detachBle = () => {};
  let transferring = false;
  let installed = false;
  let updateOnly = false;
  let pending = 0;
  let tail: Promise<unknown> = Promise.resolve();
  const writing = () => pending > 0;

  function enqueue<T>(job: () => Promise<T>): Promise<T> {
    if (!active || installed) return Promise.reject(new Error('Disconnected'));
    pending++;
    const run = tail.then(async () => {
      try {
        if (!active || installed) throw new Error('Disconnected');
        return await job();
      } finally {
        pending--;
      }
    });
    tail = run.catch(() => {});
    return run;
  }

  function stopScan() {
    if (scanning) void ble?.stopDeviceScan().catch(() => {});
    scanning = false;
    clearInterval(discoveryTimer);
  }

  signal.addEventListener('abort', () => {
    active = false;
    clearTimeout(timer);
    clearTimeout(activityTimer);
    stopScan();
    subscriptions.splice(0).forEach((sub) => sub.remove());
    void connecting?.cancelConnection().catch(() => {});
    detachBle();
  }, { once: true });

  function fail(message: string, retry = false) {
    if (!active) return;
    on.failed(message, { retry, installed });
  }

  function deadline(ms: number, message: string, retry = false) {
    clearTimeout(timer);
    timer = setTimeout(() => fail(message, retry), ms);
  }

  function install(device: Device, info: Board, release: Release) {
    return enqueue(() => transfer(device, info, release));
  }

  async function transfer(device: Device, info: Board, release: Release) {
    on.installing({ phase: 'download', version: release.version });
    const download = new AbortController();
    const stop = () => download.abort();
    signal.addEventListener('abort', stop);
    const timeout = setTimeout(stop, 60000);
    try {
      const get = async (url: string) => {
        const response = await fetch(url, { signal: download.signal });
        if (!response.ok) throw new Error('Download failed. Check your connection and try again.');
        return new Uint8Array(await response.arrayBuffer());
      };
      const image = await get(release.url);
      verifyImage(info, release, image);
      const signature = await get(release.signatureUrl);
      if (!active) return;
      const connection = platform.android ? await device.requestMTU(517) : device;
      if (!active) return;
      transferring = true;
      clearTimeout(timer);
      on.installing({ phase: 'waiting', version: release.version });
      const transferStartedAt = performance.now();
      await uploadFirmware(
        connection,
        image,
        (progress) => {
          if (!active) return;
          if (progress.phase === 'installed' && selection) {
            installation.wait({ id: selection.id, version: release.version, transferStartedAt });
          }
          on.installing({ ...progress, version: release.version });
        },
        signal,
        signature,
      );
      installed = true;
      if (active) {
        deadline(30000, 'Firmware installed. Reconnect after the machine restarts.', true);
      }
    } finally {
      clearTimeout(timeout);
      signal.removeEventListener('abort', stop);
      if (active && !installed) {
        transferring = false;
        on.installing(undefined);
        // Firmware that can only be updated sends no status the app understands.
        if (!updateOnly) deadline(4000, 'Machine updates stopped. Reconnect to resume.', true);
      }
    }
  }

  // Older firmware: everything stays blocked except the signed update.
  async function offerUpdate(device: Device, info: Board, characteristics: Characteristic[], id: string,
    advertisedName: string) {
    // Protocol 2 has no ID in its info. The advertised name carries the same factory ID.
    if (info.id !== undefined && hardwareId(info.id) !== id)
      return fail('Bluetooth identity changed. Scan for the machine again.');
    const find = (uuid: string) => characteristics.find((item) => item.uuid.toLowerCase() === uuid);
    if (!find(firmwareControl)?.isWritableWithResponse || !find(firmwareData)?.isWritableWithoutResponse)
      return fail('This firmware does not support updates from the app. Install new firmware over USB.');
    try {
      // Pair now, so that the prompt does not run into the time limit of the update request.
      // Protocol 2 encrypts only the network settings read, not the update status.
      await device.readCharacteristicForService(service, find(networkConfig)?.isReadable ? networkConfig : firmwareControl);
    } catch (error) {
      if (pairingRejected(error)) return fail(pairingFailed);
      throw error;
    }
    if (!active) return;
    clearTimeout(timer);
    updateOnly = true;
    const name = info.name || knownName(id) || advertisedName;
    on.updateOnly({ ...info, id, name, updateOnly, install: (release) => install(device, info, release) });
  }

  async function connect(device: Device, id: string, advertisedName: string) {
    stopScan();
    connecting = device;
    deadline(15000, 'Connection timed out. Move closer and try again.', true);
    try {
      await device.connect({ timeout: 10000 });
      if (!active) return;
      function disconnected() {
        if (installed) return fail('Firmware installed. Reconnect after the machine restarts.', true);
        if (transferring)
          return fail('Update interrupted. Reconnect to check the installed version.', true);
        fail('Connection lost. Reconnect to resume.', true);
      }
      subscriptions.push(device.onDisconnected(disconnected));
      device = await device.discoverAllServicesAndCharacteristics();
      const characteristics = await device.characteristicsForService(service);
      if (!active) return;
      const hasInfo = characteristics.some((item) => item.uuid.toLowerCase() === infoId && item.isReadable);
      let info: Board | undefined;
      const installAtInfoRead = installation.pending;
      if (hasInfo) {
        try {
          const value = await device.readCharacteristicForService(service, infoId);
          info = decodeInfo(toByteArray(value.value ?? ''));
        } catch {
          // Info is public. A failed read cannot establish compatibility.
        }
      }
      if (!active) return;
      if (hasInfo && !info) return fail('Machine information unavailable. Reconnect to retry.', true);
      if (!info) return fail('Machine information is missing. Check the firmware version.');
      const support = firmwareSupport(info.protocol);
      if (support === 'app-outdated') return fail('The machine firmware is newer than this app. Update the app.');
      if (support === 'none') return fail('This firmware is too old to update from the app. Install new firmware over USB.');
      if (support === 'update-only') return await offerUpdate(device, info, characteristics, id, advertisedName);
      const peerId = hardwareId(info.id);
      if (!peerId || peerId !== id) return fail('Bluetooth identity changed. Scan for the machine again.');
      const find = (uuid: string) => characteristics.find((item) => item.uuid.toLowerCase() === uuid);
      const status = find(telemetry);
      const command = find(commandCharacteristic);
      if (!status?.isReadable || !status.isNotifiable || !command?.isReadable || !command.isWritableWithResponse)
        return fail('Machine status or commands are missing. Check the firmware version.');
      const statusRequestedAt = performance.now();
      let initialStatus: Snapshot;
      {
        try {
          const value = await device.readCharacteristicForService(service, telemetry);
          initialStatus = decode(toByteArray(value.value ?? ''));
        } catch (error) {
          if (pairingRejected(error)) return fail(pairingFailed);
          throw error;
        }
      }
      function acceptActivity(data: ReturnType<typeof decodeScaleActivity>) {
        clearTimeout(activityTimer);
        if (active) {
          on.activity(data);
          activityTimer = setTimeout(on.activityLost, 1500);
        }
      }
      let initialActivity: ReturnType<typeof decodeScaleActivity>;
      try {
        const value = await device.readCharacteristicForService(service, scaleActivity);
        initialActivity = decodeScaleActivity(toByteArray(value.value ?? ''));
      } catch {
        return fail('Incompatible machine activity. Use matching app and firmware versions.');
      }
      if (!active) return;
      if (platform.android)
        device = await device.requestMTU(247).catch(() => device);
      if (!active) return;
      if (!ble || !router) return fail('Bluetooth command connection ended. Reconnect to retry.', true);
      let send: Awaited<ReturnType<typeof openBleCommands>>;
      try {
        const manager = ble;
        send = await enqueue(() => openBleCommands(device, manager, signal));
      } catch {
        return fail('Bluetooth commands unavailable or incompatible. Check the firmware version and reconnect.');
      }
      if (!active) return;
      const commandRouter = router;
      const board = info;
      const name = board.name || knownName(id) || advertisedName;
      on.seen(id, name);
      on.hasLogs(!!find(logs)?.isNotifiable);
      const read = logReader();
      function initializeStatus(bytes: Uint8Array) {
        if ((bytes[7] === 1) !== (board.machine === 'rancilio-s27')) {
          fail('Machine information does not match its status.');
          return false;
        }
        detachBle = commandRouter.attach(id, { request: (op, bytes) => enqueue(() => send(op, bytes)), failed: () => {
          fail('Bluetooth command connection stopped. Reconnecting…', true);
        } });
        acceptActivity(initialActivity);
        ready = true;
        const updatable = find(firmwareControl)?.isWritableWithResponse && find(firmwareData)?.isWritableWithoutResponse;
        on.ready({ ...board, id: peerId, name, install: updatable ? (release) => install(device, board, release) : undefined });
        return true;
      }
      let first = true;
      subscriptions.push(
        device.monitorCharacteristicForService(service, telemetry, (error, data) => {
          if (!active) return;
          if (installed && error) return disconnected();
          if (error || !data?.value)
            return fail('Bluetooth status stopped. Reconnecting…', true);
          try {
            const bytes = toByteArray(data.value);
            const state = decode(bytes);
            const firstStatus = first;
            if (first) {
              first = false;
              if (!initializeStatus(bytes)) return;
            }
            on.status(state, name);
            if (firstStatus && peerId === selection?.id)
              installation.verifyBle(installAtInfoRead, peerId, board.firmware, statusRequestedAt, initialStatus.uptime);
            if (!transferring) deadline(4000, 'Machine updates stopped. Reconnect to resume.', true);
          } catch {
            fail('Unsupported machine data. Check the firmware version.');
          }
        }),
      );
      if (find(logs)?.isNotifiable)
        subscriptions.push(
          device.monitorCharacteristicForService(service, logs, (error, data) => {
            if (!active) return;
            if (error || !data?.value)
              return on.notice('Log stream stopped. Reconnect to resume logging.');
            const batch = read(toByteArray(data.value));
            if (batch.length) {
              const time = new Date().toTimeString().slice(0, 8);
              const parsed = batch.map((line) => {
                const match = logFormat.exec(line);
                return match
                  ? { time, source: match[1], text: match[2] }
                  : { time, source: 'Other', text: line };
              });
              on.lines(parsed);
            }
          }),
        );
      if (find(network)?.isWritableWithResponse && find(networkConfig)?.isReadable)
        watchNetwork(device, signal, enqueue, writing, on.network);
      subscriptions.push(device.monitorCharacteristicForService(service, scaleActivity, (error, data) => {
        if (!active || !ready) return;
        try {
          if (error || !data?.value) throw new Error('Scale activity unavailable');
          acceptActivity(decodeScaleActivity(toByteArray(data.value)));
        } catch {
          on.activityLost();
        }
      }));
    } catch (error) {
      if (active && gattAuthorizationRejected(error)) {
        on.notice(pairingFailed);
        return fail(pairingFailed);
      }
      fail('Could not connect. Check that no other device is connected.', true);
    }
  }

  async function startBle() {
    if (!(await platform.allowed())) return fail('Allow Bluetooth access in Settings, then try again.');
    if (!active) return;
    const manager = ble = platform.manager();
    deadline(20000, 'Bluetooth did not start. Check permissions and try again.', true);
    subscriptions.push(
      manager.onStateChange((state: `${State}`) => {
        if (!active || state === 'Unknown' || state === 'Resetting') return;
        if (state === 'Unauthorized')
          return fail('Allow Bluetooth access in Settings, then try again.');
        if (state === 'Unsupported')
          return fail('This device does not support Bluetooth LE.');
        if (state !== 'PoweredOn') return fail('Turn on Bluetooth and try again.', true);
        if (connecting || scanning) return;
        scanning = true;
        clearTimeout(timer);
        if (!selection) discoveryTimer = setInterval(on.scanning, 1000);
        void manager
          .startDeviceScan([service], { allowDuplicates: !selection }, (error, device) => {
            if (!active || !scanning) return;
            if (error) return fail('Scan failed. Check Bluetooth permissions and try again.', true);
            const name = device?.localName ?? device?.name;
            const id = bleAdvertisedId(name);
            if (!device || !name || !id) return;
            on.seen(id, knownName(id) ?? name);
            if (id === selection?.id) void connect(device, id, name);
          })
          .catch(() => fail('Could not start scanning. Check Bluetooth permissions.', true));
      }, true),
    );
  }
  void startBle().catch(() => fail('Could not access Bluetooth. Check device settings.'));
}
