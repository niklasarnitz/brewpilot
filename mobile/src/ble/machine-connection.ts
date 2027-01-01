import { toByteArray } from 'base64-js';
import type { BleManager, Characteristic, Device, State, Subscription } from 'react-native-ble-plx';
import { type Board, decodeInfo, type Release, verifyImage } from '@/ble/firmware';
import { commandCharacteristic, openBleCommands } from '@/ble/machine-commands';
import { decodeScaleActivity } from '@/ble/machine-settings';
import { firmwareControl, firmwareData, type UpdateProgress, uploadFirmware } from '@/ble/ota';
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
  type Snapshot,
  telemetry,
} from '@/ble/protocol';
import { watchNetwork } from '@/ble/watch-network';
import { WriteQueue } from '@/ble/write-queue';
import type { bleInstall } from '@/lib/ble-install';
import type { createCommandRouter } from '@/lib/machine-commands';
import { bleAdvertisedId, gattAuthorizationRejected, hardwareId, pairingRejected } from '@/lib/machine-identity';

// Firmware lines read "[SOURCE] [task] message" (src/Log.cpp).
export type LogLine = { id: number; source: string; text: string; time: string };
const logFormat = /^\[([^\]]+)\] \[[^\]]*\] (.*)$/;
const pairingFailed = 'Bluetooth pairing did not complete. Reconnect and accept the pairing prompt.';

export type ConnectedBoard = Board & {
  install?: (release: Release) => Promise<void>;
  name: string;
  updateOnly?: true;
};

type ScaleActivity = ReturnType<typeof decodeScaleActivity>;

type Options = {
  installation: ReturnType<typeof bleInstall>;
  knownName: (id: string) => string | undefined;
  on: {
    activity: (data: ScaleActivity) => void;
    activityLost: () => void;
    // The attempt is over. The receiver must abort its signal.
    failed: (message: string, how: { installed: boolean; retry: boolean }) => void;
    hasLogs: (available: boolean) => void;
    installing: (progress?: UpdateProgress & { version: string }) => void;
    lines: (lines: LogLine[]) => void;
    network: Parameters<typeof watchNetwork>[4];
    notice: (message: string) => void;
    ready: (board: ConnectedBoard) => void; // Before the first status.
    scanning: () => void; // Every second while looking for any machine.
    seen: (id: string, name: string) => void;
    status: (state: Snapshot, name: string) => void;
    updateOnly: (board: ConnectedBoard) => void; // Older firmware. No status follows.
  };
  platform: { allowed: () => Promise<boolean>; android: boolean; manager: () => BleManager };
  router?: ReturnType<typeof createCommandRouter>;
  selection?: { id: string }; // Without one, only scan.
};

type Machine = {
  board: Board;
  characteristics: Characteristic[];
  device: Device;
  id: string;
  name: string;
};

type Session = Machine & {
  initialActivity: ScaleActivity;
  initialStatus: { requestedAt: number; state: Snapshot };
  pendingInstall: Options['installation']['pending'];
  router: NonNullable<Options['router']>;
  send: Awaited<ReturnType<typeof openBleCommands>>;
};

function find(characteristics: Characteristic[], uuid: string) {
  return characteristics.find((item) => item.uuid.toLowerCase() === uuid);
}

let lineCount = 0;

function parseLogLine(time: string, line: string): LogLine {
  const match = logFormat.exec(line);
  const id = ++lineCount;
  return match ? { id, time, source: match[1], text: match[2] } : { id, time, source: 'Other', text: line };
}

async function download(url: string, signal: AbortSignal) {
  const response = await fetch(url, { signal });
  if (!response.ok) throw new Error('Download failed. Check your connection and try again.');
  return new Uint8Array(await response.arrayBuffer());
}

// One Bluetooth attempt: scan, connect, check the machine, then stream until the signal aborts.
export class MachineConnection {
  private readonly signal: AbortSignal;
  private readonly selection: Options['selection'];
  private readonly platform: Options['platform'];
  private readonly router: Options['router'];
  private readonly installation: Options['installation'];
  private readonly knownName: Options['knownName'];
  private readonly on: Options['on'];
  private readonly queue = new WriteQueue(() => !this.active || this.installed);
  private readonly subscriptions: Subscription[] = [];
  private manager?: BleManager;
  private connecting?: Device;
  private timer?: ReturnType<typeof setTimeout>;
  private activityTimer?: ReturnType<typeof setTimeout>;
  private discoveryTimer?: ReturnType<typeof setInterval>;
  private detachCommands?: () => void;
  private scanning = false;
  private ready = false;
  private transferring = false;
  private installed = false;
  private updateOnly = false;

  constructor(signal: AbortSignal, { selection, platform, router, installation, knownName, on }: Options) {
    this.signal = signal;
    this.selection = selection;
    this.platform = platform;
    this.router = router;
    this.installation = installation;
    this.knownName = knownName;
    this.on = on;
  }

  start() {
    this.signal.addEventListener('abort', () => this.close(), { once: true });
    void this.watchAdapter().catch(() => this.fail('Could not access Bluetooth. Check device settings.'));
  }

  private get active() {
    return !this.signal.aborted;
  }

  private close() {
    clearTimeout(this.timer);
    clearTimeout(this.activityTimer);
    this.stopScan();
    for (const sub of this.subscriptions.splice(0)) sub.remove();
    void this.connecting?.cancelConnection().catch(() => {});
    this.detachCommands?.();
  }

  private fail(message: string, retry = false) {
    if (!this.active) return;
    this.on.failed(message, { retry, installed: this.installed });
  }

  private deadline(ms: number, message: string, retry = false) {
    clearTimeout(this.timer);
    this.timer = setTimeout(() => this.fail(message, retry), ms);
  }

  private async watchAdapter() {
    if (!(await this.platform.allowed())) return this.fail('Allow Bluetooth access in Settings, then try again.');
    if (!this.active) return;
    const manager = this.manager = this.platform.manager();
    this.deadline(20_000, 'Bluetooth did not start. Check permissions and try again.', true);
    this.subscriptions.push(manager.onStateChange((state) => this.adapterChanged(manager, state), true));
  }

  private adapterChanged(manager: BleManager, state: `${State}`) {
    if (!this.active || state === 'Unknown' || state === 'Resetting') return;
    if (state === 'Unauthorized')
      return this.fail('Allow Bluetooth access in Settings, then try again.');
    if (state === 'Unsupported')
      return this.fail('This device does not support Bluetooth LE.');
    if (state !== 'PoweredOn') return this.fail('Turn on Bluetooth and try again.', true);
    if (this.connecting || this.scanning) return;
    this.startScan(manager);
  }

  private startScan(manager: BleManager) {
    this.scanning = true;
    clearTimeout(this.timer);
    if (!this.selection) this.discoveryTimer = setInterval(this.on.scanning, 1000);
    void manager
      .startDeviceScan([service], { allowDuplicates: !this.selection }, (error, device) => this.scanned(error, device))
      .catch(() => this.fail('Could not start the search. Check Bluetooth permissions.', true));
  }

  private stopScan() {
    if (this.scanning) void this.manager?.stopDeviceScan().catch(() => {});
    this.scanning = false;
    clearInterval(this.discoveryTimer);
  }

  private scanned(error: Error | null, device: Device | null) {
    if (!this.active || !this.scanning) return;
    if (error) return this.fail('Search failed. Check Bluetooth permissions and try again.', true);
    const name = device?.localName ?? device?.name;
    const id = bleAdvertisedId(name);
    if (!device || !name || !id) return;
    this.on.seen(id, this.knownName(id) ?? name);
    if (id === this.selection?.id) void this.connect(device, id, name);
  }

  private async connect(device: Device, id: string, advertisedName: string) {
    this.stopScan();
    this.connecting = device;
    this.deadline(15_000, 'Connection timed out. Move closer and try again.', true);
    try {
      await this.open(device, id, advertisedName);
    } catch (error) {
      if (this.active && gattAuthorizationRejected(error)) {
        this.on.notice(pairingFailed);
        return this.fail(pairingFailed);
      }
      this.fail('Could not connect. Check that no other device is connected.', true);
    }
  }

  private async open(found: Device, id: string, advertisedName: string) {
    await found.connect({ timeout: 10_000 });
    if (!this.active) return;
    this.subscriptions.push(found.onDisconnected(() => this.disconnected()));
    const device = await found.discoverAllServicesAndCharacteristics();
    const characteristics = await device.characteristicsForService(service);
    if (!this.active) return;
    const pendingInstall = this.installation.pending;
    const board = await this.readBoard(device, characteristics);
    if (!this.active || !board) return;
    const support = firmwareSupport(board.protocol);
    if (support === 'app-outdated') return this.fail('The machine firmware is newer than this app. Update the app.');
    if (support === 'none') return this.fail('This firmware is too old to update from the app. Install new firmware over USB.');
    const name = board.name || this.knownName(id) || advertisedName;
    const machine = { device, id, name, board, characteristics };
    if (support === 'update-only') return await this.offerUpdate(machine);
    if (hardwareId(board.id) !== id) return this.fail('Bluetooth identity changed. Search for the machine again.');
    const session = await this.openSession(machine, pendingInstall);
    if (session) this.stream(session);
  }

  private disconnected() {
    if (this.installed) return this.fail('Firmware installed. Reconnect after the machine restarts.', true);
    if (this.transferring)
      return this.fail('Update interrupted. Reconnect to check the installed version.', true);
    this.fail('Connection lost. Reconnect to resume.', true);
  }

  private async readBoard(device: Device, characteristics: Characteristic[]) {
    if (!find(characteristics, infoId)?.isReadable) {
      this.fail('Machine information is missing. Check the firmware version.');
      return;
    }
    try {
      const { value } = await device.readCharacteristicForService(service, infoId);
      const board = decodeInfo(toByteArray(value ?? ''));
      if (board) return board;
    } catch {
      // Info is public. A failed read cannot establish compatibility.
    }
    this.fail('Machine information unavailable. Reconnect to retry.', true);
  }

  // Older firmware: everything stays blocked except the signed update.
  private async offerUpdate({ device, id, name, board, characteristics }: Machine) {
    // Protocol 2 has no ID in its info. The advertised name carries the same factory ID.
    if (board.id !== undefined && hardwareId(board.id) !== id)
      return this.fail('Bluetooth identity changed. Search for the machine again.');
    if (!find(characteristics, firmwareControl)?.isWritableWithResponse
      || !find(characteristics, firmwareData)?.isWritableWithoutResponse)
      return this.fail('This firmware does not support updates from the app. Install new firmware over USB.');
    try {
      // Pair now, so that the prompt does not run into the time limit of the update request.
      // Protocol 2 encrypts only the network settings read, not the update status.
      await device.readCharacteristicForService(service,
        find(characteristics, networkConfig)?.isReadable ? networkConfig : firmwareControl);
    } catch (error) {
      if (pairingRejected(error)) return this.fail(pairingFailed);
      throw error;
    }
    if (!this.active) return;
    clearTimeout(this.timer);
    this.updateOnly = true;
    this.on.updateOnly({ ...board, id, name, updateOnly: true, install: (release) => this.install(device, board, release) });
  }

  private async openSession(machine: Machine, pendingInstall: Session['pendingInstall']): Promise<Session | undefined> {
    const status = find(machine.characteristics, telemetry);
    const command = find(machine.characteristics, commandCharacteristic);
    if (!status?.isReadable || !status.isNotifiable || !command?.isReadable || !command.isWritableWithResponse) {
      this.fail('Machine status or commands are missing. Check the firmware version.');
      return;
    }
    const initialStatus = await this.readStatus(machine.device);
    if (!this.active || !initialStatus) return;
    const initialActivity = await this.readActivity(machine.device);
    if (!this.active || !initialActivity) return;
    const device = this.platform.android
      ? await machine.device.requestMTU(247).catch(() => machine.device)
      : machine.device;
    if (!this.active) return;
    const { manager, router } = this;
    if (!manager || !router) {
      this.fail('Bluetooth command connection ended. Reconnect to retry.', true);
      return;
    }
    const send = await this.openCommands(device, manager);
    if (!this.active || !send) return;
    return { ...machine, device, router, send, pendingInstall, initialStatus, initialActivity };
  }

  private async readStatus(device: Device) {
    const requestedAt = performance.now();
    try {
      const { value } = await device.readCharacteristicForService(service, telemetry);
      return { state: decode(toByteArray(value ?? '')), requestedAt };
    } catch (error) {
      if (!pairingRejected(error)) throw error;
      this.fail(pairingFailed);
    }
  }

  private async readActivity(device: Device) {
    try {
      const { value } = await device.readCharacteristicForService(service, scaleActivity);
      return decodeScaleActivity(toByteArray(value ?? ''));
    } catch {
      this.fail('Incompatible machine activity. Use matching app and firmware versions.');
    }
  }

  private async openCommands(device: Device, manager: BleManager) {
    try {
      return await this.queue.add(() => openBleCommands(device, manager, this.signal));
    } catch {
      this.fail('Bluetooth commands unavailable or incompatible. Check the firmware version and reconnect.');
    }
  }

  private stream(session: Session) {
    const { device, id, name, characteristics } = session;
    const hasLogs = !!find(characteristics, logs)?.isNotifiable;
    this.on.seen(id, name);
    this.on.hasLogs(hasLogs);
    this.subscriptions.push(device.monitorCharacteristicForService(service, telemetry,
      (error, data) => this.statusReceived(session, error, data)));
    if (hasLogs) {
      const read = logReader();
      this.subscriptions.push(device.monitorCharacteristicForService(service, logs,
        (error, data) => this.logsReceived(read, error, data)));
    }
    const hasNetwork = find(characteristics, network)?.isWritableWithResponse && find(characteristics, networkConfig)?.isReadable;
    // Keep the form mounted without letting it write through the previous connection.
    this.on.network((old) => {
      if (!old) return hasNetwork ? undefined : null;
      return { ...old, unavailable: hasNetwork ? 'reading' : 'missing', link: null, tlsIssue: undefined };
    });
    if (hasNetwork)
      watchNetwork(device, this.signal, (job) => this.queue.add(job), () => this.queue.busy, this.on.network);
    this.subscriptions.push(device.monitorCharacteristicForService(service, scaleActivity,
      (error, data) => this.activityReceived(error, data)));
  }

  private statusReceived(session: Session, error: Error | null, data: Characteristic | null) {
    if (!this.active) return;
    if (this.installed && error) return this.disconnected();
    if (error || !data?.value)
      return this.fail('Bluetooth status stopped. Reconnecting…', true);
    try {
      const bytes = toByteArray(data.value);
      const state = decode(bytes);
      const first = !this.ready;
      if (first && !this.beginSession(session, bytes)) return;
      this.on.status(state, session.name);
      if (first) {
        const { id, board, pendingInstall, initialStatus } = session;
        this.installation.verifyBle(pendingInstall, id, board.firmware, initialStatus.requestedAt, initialStatus.state.uptime);
      }
      if (!this.transferring) this.deadline(4000, 'Machine updates stopped. Reconnect to resume.', true);
    } catch {
      this.fail('Unsupported machine data. Check the firmware version.');
    }
  }

  // The first status confirms the machine model. Commands and updates are possible from here on.
  private beginSession({ device, id, name, board, characteristics, router, send, initialActivity }: Session, status: Uint8Array) {
    if ((status[7] === 1) !== (board.machine === 'rancilio-s27')) {
      this.fail('Machine information does not match its status.');
      return false;
    }
    this.detachCommands = router.attach(id, {
      request: (op, bytes) => this.queue.add(() => send(op, bytes)),
      failed: () => this.fail('Bluetooth command connection stopped. Reconnecting…', true),
    });
    this.acceptActivity(initialActivity);
    this.ready = true;
    const updatable = find(characteristics, firmwareControl)?.isWritableWithResponse
      && find(characteristics, firmwareData)?.isWritableWithoutResponse;
    this.on.ready({ ...board, id, name, install: updatable ? (release) => this.install(device, board, release) : undefined });
    return true;
  }

  private logsReceived(read: ReturnType<typeof logReader>, error: Error | null, data: Characteristic | null) {
    if (!this.active) return;
    if (error || !data?.value)
      return this.on.notice('Log stream stopped. Reconnect to resume logging.');
    const batch = read(toByteArray(data.value));
    if (batch.length === 0) return;
    const time = new Date().toTimeString().slice(0, 8);
    this.on.lines(batch.map((line) => parseLogLine(time, line)));
  }

  private activityReceived(error: Error | null, data: Characteristic | null) {
    if (!this.active || !this.ready) return;
    try {
      if (error || !data?.value) throw new Error('Scale activity unavailable');
      this.acceptActivity(decodeScaleActivity(toByteArray(data.value)));
    } catch {
      this.on.activityLost();
    }
  }

  private acceptActivity(data: ScaleActivity) {
    clearTimeout(this.activityTimer);
    if (!this.active) return;
    this.on.activity(data);
    this.activityTimer = setTimeout(this.on.activityLost, 1500);
  }

  private install(device: Device, board: Board, release: Release) {
    return this.queue.add(() => this.transfer(device, board, release));
  }

  private async transfer(device: Device, board: Board, release: Release) {
    const { version } = release;
    this.on.installing({ phase: 'download', version });
    const downloads = new AbortController();
    const stop = () => downloads.abort();
    this.signal.addEventListener('abort', stop);
    const timeout = setTimeout(stop, 60_000);
    try {
      const image = await download(release.url, downloads.signal);
      verifyImage(board, release, image);
      const signature = await download(release.signatureUrl, downloads.signal);
      if (!this.active) return;
      const connection = this.platform.android ? await device.requestMTU(517) : device;
      if (!this.active) return;
      this.transferring = true;
      clearTimeout(this.timer);
      this.on.installing({ phase: 'waiting', version });
      const startedAt = performance.now();
      await uploadFirmware(connection, image, (progress) => this.uploadProgressed(progress, version, startedAt),
        this.signal, signature);
      this.installed = true;
      if (this.active) this.deadline(30_000, 'Firmware installed. Reconnect after the machine restarts.', true);
    } finally {
      clearTimeout(timeout);
      this.signal.removeEventListener('abort', stop);
      if (this.active && !this.installed) this.transferFailed();
    }
  }

  private uploadProgressed(progress: UpdateProgress, version: string, transferStartedAt: number) {
    if (!this.active) return;
    if (progress.phase === 'installed' && this.selection)
      this.installation.wait({ id: this.selection.id, version, transferStartedAt });
    this.on.installing({ ...progress, version });
  }

  private transferFailed() {
    this.transferring = false;
    this.on.installing(undefined);
    // Firmware that can only be updated sends no status the app understands.
    if (!this.updateOnly) this.deadline(4000, 'Machine updates stopped. Reconnect to resume.', true);
  }
}
