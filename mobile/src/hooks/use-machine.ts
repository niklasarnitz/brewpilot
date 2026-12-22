import { useCallback, useEffect, useMemo, useRef, useState } from 'react';
import { Alert, PermissionsAndroid, Platform } from 'react-native';
import { BleATTErrorCode, BleError, BleManager, Device, State, Subscription } from 'react-native-ble-plx';
import { fromByteArray, toByteArray } from 'base64-js';
import * as storage from 'expo-secure-store';
import { Board, decodeInfo, Release, verifyImage } from '@/ble/firmware';
import { firmwareControl, firmwareData, UpdateProgress, uploadFirmware } from '@/ble/ota';
import { commandCharacteristic, enrollLan, enrollmentCharacteristic, openBleCommands } from '@/ble/machine-commands';
import { decodeScaleActivity, machineCommands as machineSettings, selectScaleObservation, type MachineSettings } from '@/ble/machine-settings';
import {
  telemetry,
  infoId,
  decode,
  decodeNetwork,
  decodeNetworkConfig,
  decodeNetworkTlsIssue,
  logReader,
  logs,
  network,
  networkConfig,
  networkTlsIssue,
  newestProtocol,
  saveNetwork,
  scaleActivity,
  service,
  Snapshot,
} from '@/ble/protocol';
import { bleRecovery } from '@/lib/ble-recovery';
import { bootedAfterTransfer, installFailure } from '@/lib/ble-install';
import { machineCommands, type MachineRequest } from '@/lib/machine-commands';
import { machineDiscovery } from '@/lib/machine-discovery';
import {
  bleAdvertisedId, gattAuthorizationRejected, hardwareId, LanEnrollmentRejected,
  lanIPv4, updateLanEnrollment, type LanCredential,
} from '@/lib/machine-identity';
import { allowLan, discoverLan, lanConnection, loadEnrollment, saveEnrollment } from '@/lib/machine-lan';
import { removeArchivedShot } from '@/lib/shot-store';
import { useShotHistory } from '@/hooks/use-shot-history';

type Machine = { id: string; name?: string };
type Request = { scan: true } | (Machine & { ip?: string; attempt?: number; renewLan?: true });
type Discovery = ReturnType<typeof machineDiscovery>;
type Transport = 'lan' | 'ble';
// Firmware lines read "[SOURCE] [task] message" (src/Log.cpp).
export type LogLine = { time: string; source: string; text: string };
const logFormat = /^\[([^\]]+)\] \[[^\]]*\] (.*)$/;
const maxAttempts = 4;
const savedKey = 'machine-discovery-v3';
const enrollmentWarning = 'Saved Wi-Fi credentials are unreadable. Choose “Set up Wi-Fi access again” to replace them over Bluetooth.';
let manager: BleManager | undefined;

async function allowed() {
  if (Platform.OS !== 'android') return true;
  const p = PermissionsAndroid.PERMISSIONS;
  const result = await PermissionsAndroid.requestMultiple(
    Platform.Version >= 31 ? [p.BLUETOOTH_SCAN, p.BLUETOOTH_CONNECT] : [p.ACCESS_FINE_LOCATION],
  );
  return Object.values(result).every((value) => value === 'granted');
}

export function useMachine() {
  const discovery = useRef(machineDiscovery());
  const savedMachines = useRef(new Map<string, Machine>());
  const commands = useRef<{ selection: Request; router: ReturnType<typeof machineCommands> }>(undefined);
  const [saved, setSaved] = useState<Machine>();
  const [remembered, setRemembered] = useState<Machine[]>([]);
  const [restored, setRestored] = useState(false);
  const [request, changeRequest] = useState<Request>();
  const [nearby, setNearby] = useState<ReturnType<Discovery['list']>>([]);
  const [transport, setTransport] = useState<Transport>();
  const [commandReady, setCommandReady] = useState(false);
  const [available, setAvailable] = useState<Transport[]>([]);
  const [wifiFirmware, setWifiFirmware] = useState<{
    id: string;
    selection: Request;
    active: () => boolean;
    close: () => void;
    firmware: ReturnType<typeof lanConnection>['firmware'];
    installFirmware: ReturnType<typeof lanConnection>['installFirmware'];
    checkFirmware: ReturnType<typeof lanConnection>['checkFirmware'];
  }>();
  const [snapshot, setSnapshot] = useState<Snapshot>();
  const [hasLogs, setHasLogs] = useState(false);
  const [board, setBoard] = useState<
    Board & { name: string; infoReadAt: number; install?: (release: Release) => Promise<void> }
  >();
  const [updating, setUpdating] = useState<UpdateProgress & { version: string }>();
  const pendingInstall = useRef<{ id: string; version: string; transferStartedAt: number }>(undefined);
  const [mqtt, setMqtt] = useState<{
    link: number | 'applying' | null;
    tlsIssue?: string;
    // Undefined when the saved settings could not be read.
    config?: ReturnType<typeof decodeNetworkConfig>;
    // The characteristic exists but its read failed. Don't replace unknown settings.
    configFailed: boolean;
    // Reads the saved settings again after a failed read.
    reload: () => Promise<void>;
    save: (payload: Uint8Array) => Promise<string>;
  }>();
  const [lines, setLines] = useState<LogLine[]>([]);
  const [notice, setNotice] = useState('');
  const [reconnecting, setReconnecting] = useState(false);
  const send = useCallback<MachineRequest>((operation, payload, forEdit) => {
    const active = commands.current;
    if (active && active.selection === request) return active.router.request(operation, payload, forEdit);
    return Promise.reject(new Error('No command connection to the selected machine'));
  }, [request]);
  const machineId = request && 'id' in request ? request.id : undefined;
  const shotHistory = useShotHistory(machineId, commandReady && !updating ? send : undefined, snapshot);
  const [settings, setSettings] = useState<MachineSettings>();
  const [activity, setActivity] = useState<ReturnType<typeof decodeScaleActivity>>();
  const [activityFresh, setActivityFresh] = useState(false);
  const commandsOnline = commandReady && !updating;
  const edits = useMemo(() => ({
    program: (...args: Parameters<ReturnType<typeof machineSettings>['teach']>) => machineSettings(send).teach(...args),
    endProgram: () => machineSettings(send).teach('disarm'),
    calibrate: (...args: Parameters<ReturnType<typeof machineSettings>['calibrate']>) => machineSettings(send).calibrate(...args),
    endCalibration: (group: number) => machineSettings(send).calibrate('disarm', group),
  }), [send]);

  useEffect(() => {
    if (updating?.phase !== 'installed') return;
    const attempt = pendingInstall.current;
    const timeout = setTimeout(() => {
      if (!attempt || pendingInstall.current !== attempt) return;
      pendingInstall.current = undefined;
      setUpdating(undefined);
      setNotice(installFailure(attempt.version));
    }, 90000);
    return () => clearTimeout(timeout);
  }, [updating]);

  useEffect(() => {
    if (!commandsOnline) return;
    const machineApi = machineSettings(send);
    let active = true;
    let timer: ReturnType<typeof setTimeout>;
    async function poll() {
      const data = await machineApi.settings().catch(() => undefined);
      if (!active) return;
      if (data) setSettings(data);
      timer = setTimeout(() => void poll(), 1000);
    }
    void poll();
    return () => { active = false; clearTimeout(timer); };
  }, [commandsOnline, send]);

  useEffect(() => {
    if (!commandsOnline || transport !== 'lan') return;
    const machineApi = machineSettings(send);
    let active = true;
    let timer: ReturnType<typeof setTimeout>;
    const expire = () => setActivityFresh(false);
    let freshness = setTimeout(expire, 1500);
    async function poll() {
      const data = await machineApi.scaleActivity().catch(() => undefined);
      if (!active) return;
      clearTimeout(freshness);
      if (data) {
        setActivity(data);
        freshness = setTimeout(expire, 1500);
      }
      setActivityFresh(!!data);
      timer = setTimeout(() => void poll(), 600);
    }
    void poll();
    return () => { active = false; clearTimeout(timer); clearTimeout(freshness); };
  }, [commandsOnline, send, transport]);

  function setRequest(next?: Request) {
    commands.current?.router.close();
    commands.current = undefined;
    wifiFirmware?.close();
    setTransport(undefined);
    setCommandReady(false);
    setAvailable([]);
    setWifiFirmware(undefined);
    setNotice('');
    setNearby([]);
    setLines([]);
    setHasLogs(false);
    setBoard(undefined);
    pendingInstall.current = undefined;
    setUpdating(undefined);
    setMqtt(undefined);
    setSettings(undefined);
    setActivity(undefined);
    setActivityFresh(false);
    setSnapshot(undefined);
    setReconnecting(false);
    changeRequest(next);
  }

  useEffect(() => {
    let active = true;
    async function restore() {
      try {
        const raw = await storage.getItemAsync(savedKey);
        if (!active) return;
        if (!raw) return;
        const remembered: ReturnType<Discovery['remember']> = JSON.parse(raw);
        discovery.current = machineDiscovery(remembered);
        savedMachines.current = new Map(remembered.machines.map((machine) => [machine.id, machine]));
        setRemembered([...savedMachines.current.values()]);
        setSaved(remembered.machines.find((machine) => machine.id === remembered.lastSelectedId));
      } catch {
        if (active) setNotice('Could not load your last machine. Scan to connect.');
      } finally {
        if (active) setRestored(true);
      }
    }
    void restore();
    return () => { active = false; };
  }, []);

  useEffect(() => {
    if (!request) return;
    const current: Request = request;
    const selection = 'id' in current ? current : undefined;
    const registry = discovery.current;
    const lifetime = new AbortController();
    const open = () => !lifetime.signal.aborted;
    let bleReady = false;
    let lanReady = false;
    let connectedOnce = false;
    let bleError = '';
    let credential: LanCredential | undefined;
    let renewLan = selection?.renewLan === true;
    let enrollmentUnreadable = false;
    let enrollmentBlocked = false;
    let lanTimer: ReturnType<typeof setTimeout>;
    let outageTimer: ReturnType<typeof setTimeout> | undefined;
    let lanAbort: AbortController | undefined;
    let detachLan = () => {};
    const router = selection && machineCommands(selection.id);
    // Keep the previously enrolled pin. A new advertisement or an ordinary reconnect cannot rotate it.
    const enrollment = selection && loadEnrollment(selection.id).then((value) => ({ value }), () => {
      enrollmentUnreadable = true;
      if (open() && !renewLan) setNotice(enrollmentWarning);
      return undefined;
    });
    if (router) commands.current = { selection: current, router };

    function publishTransports() {
      setAvailable([...(lanReady ? ['lan' as const] : []), ...(bleReady ? ['ble' as const] : [])]);
      setTransport(lanReady ? 'lan' : bleReady ? 'ble' : undefined);
      setCommandReady(lanReady || bleReady);
    }

    function retrySelection(message: string) {
      if (!open() || bleReady || lanReady) return;
      router?.close();
      const attempt = connectedOnce ? 0 : selection?.attempt ?? 0;
      if (selection && (connectedOnce || attempt > 0) && attempt < maxAttempts) {
        setReconnecting(true);
        changeRequest({ id: selection.id, name: selection.name, ip: selection.ip, attempt: attempt + 1 });
        return;
      }
      setReconnecting(false);
      const installAttempt = pendingInstall.current;
      if (installAttempt) finishInstall(installAttempt);
      else setNotice(enrollmentUnreadable ? enrollmentWarning : message);
      setNearby([]);
      setSettings(undefined);
      setSnapshot(undefined);
      changeRequest(undefined);
    }

    function publishNearby() {
      if (!selection && open()) setNearby(registry.list(performance.now()).filter((item) => item.endpoints.length));
    }

    function lanEndpoint() {
      return registry.list(performance.now()).find((item) => item.id === selection?.id)
        ?.endpoints.find((item) => item.transport === 'lan');
    }

    function rememberMachine(name?: string) {
      if (!selection) return;
      registry.select(selection.id);
      const machine = { id: selection.id, name: name ?? savedMachines.current.get(selection.id)?.name };
      savedMachines.current.set(machine.id, machine);
      const machines = [...savedMachines.current.values()];
      setSaved(machine);
      setRemembered(machines);
      void storage.setItemAsync(savedKey, JSON.stringify({ machines, lastSelectedId: machine.id })).catch(() => {
        if (open()) setNotice('Could not save this machine for next time.');
      });
    }

    function acceptStatus(state: Snapshot, source: Transport, name?: string) {
      if (!selection || !open()) return;
      if (!connectedOnce) {
        connectedOnce = true;
        rememberMachine(name ?? selection.name);
        setNotice(enrollmentUnreadable && !renewLan ? enrollmentWarning : '');
      }
      clearTimeout(outageTimer);
      outageTimer = undefined;
      setReconnecting(false);
      if (source === 'lan' || !lanReady) setSnapshot(state);
    }

    function finishInstall(attempt: NonNullable<typeof pendingInstall.current>, running?: string) {
      if (!open() || pendingInstall.current !== attempt || attempt.id !== selection?.id) return;
      pendingInstall.current = undefined;
      setUpdating(undefined);
      const failure = installFailure(attempt.version, running);
      if (failure) setNotice(failure);
    }

    function dropLan() {
      lanAbort?.abort();
      detachLan();
      if (!lanReady || !open()) return;
      lanReady = false;
      setActivityFresh(false);
      setWifiFirmware(undefined);
      publishTransports();
      if (!bleReady) {
        setReconnecting(true);
        clearTimeout(outageTimer);
        outageTimer = setTimeout(() => retrySelection('Connection lost. Reconnect to resume.'), 12000);
      }
    }

    async function scanLan() {
      const now = performance.now();
      const found = await discoverLan();
      if (!open()) return;
      for (const item of found)
        registry.observe({ ...item, name: savedMachines.current.get(item.id)?.name, transport: 'lan', observedAt: now, expiresAt: now + 12000 });
      publishNearby();
    }

    async function startLan() {
      if (!(await allowLan()) || !open()) return;
      if (!selection || !router) {
        const browse = async () => {
          await scanLan().catch(() => {});
          if (open()) lanTimer = setTimeout(() => void browse(), 2000);
        };
        await browse();
        return;
      }
      const saved = await enrollment;
      if (!open()) return;
      if (!selection.renewLan) credential ??= saved?.value;
      if (selection.ip && saved && !credential)
        setNotice('Connect over Bluetooth once to enable Wi-Fi for this machine.');
      const target = selection;
      const commandRouter = router;
      async function probe() {
        if (!open() || enrollmentBlocked) return;
        if (!credential) {
          lanTimer = setTimeout(() => void probe(), 1500);
          return;
        }
        const address = target.ip ?? lanEndpoint()?.address;
        if (!address) {
          await scanLan().catch(() => {});
          if (open()) lanTimer = setTimeout(() => void probe(), 800);
          return;
        }
        const signal = new AbortController();
        lanAbort = signal;
        const link = lanConnection(target.id, address, credential, signal.signal);
        let checkingInstall = false;
        async function checkInstall(state: Snapshot, requestedAt: number) {
          const attempt = pendingInstall.current;
          if (!attempt || attempt.id !== target.id || checkingInstall ||
              !bootedAfterTransfer(attempt.transferStartedAt, requestedAt, state.uptime)) return;
          checkingInstall = true;
          const health = await machineSettings(link.commands).health().catch(() => undefined);
          if (!signal.signal.aborted && health) finishInstall(attempt, health.firmware);
          checkingInstall = false;
        }
        try {
          const requestedAt = performance.now();
          const [state, scaleState] = await Promise.all([
            link.status().then(decode), machineSettings(link.commands).scaleActivity(),
          ]);
          if (!open() || signal.signal.aborted) return;
          detachLan = commandRouter.attach('lan', target.id, { request: link.commands, failed: dropLan });
          setActivity(scaleState);
          setActivityFresh(true);
          lanReady = true;
          setWifiFirmware({
            id: target.id, selection: current,
            active: () => open() && !signal.signal.aborted && commands.current?.router === commandRouter,
            close: () => signal.abort(),
            firmware: link.firmware,
            installFirmware: link.installFirmware,
            checkFirmware: link.checkFirmware,
          });
          publishTransports();
          acceptStatus(state, 'lan');
          void checkInstall(state, requestedAt);
          if (target.ip && !target.attempt) bluetooth.start();
        } catch {
          signal.abort();
          if (open()) {
            await scanLan().catch(() => {});
            if (open()) lanTimer = setTimeout(() => void probe(), 1500);
          }
          return;
        }
        async function poll() {
          if (!open()) return;
          try {
            const requestedAt = performance.now();
            const state = decode(await link.status());
            if (!open() || signal.signal.aborted) throw new Error('LAN connection ended');
            acceptStatus(state, 'lan');
            void checkInstall(state, requestedAt);
            lanTimer = setTimeout(() => void poll(), 600);
          } catch {
            if (!open()) return;
            dropLan();
            await scanLan().catch(() => {});
            if (open()) lanTimer = setTimeout(() => void probe(), 1000);
          }
        }
        lanTimer = setTimeout(() => void poll(), 600);
      }
      await probe();
    }

    const bluetooth = bleRecovery((signal, endAttempt) => {
      let active = true;
      let scanning = false;
      let connecting: Device | undefined;
      const subscriptions: Subscription[] = [];
      let timer: ReturnType<typeof setTimeout>;
      let networkTimer: ReturnType<typeof setTimeout>;
      let activityTimer: ReturnType<typeof setTimeout>;
      let discoveryTimer: ReturnType<typeof setInterval>;
      let detachBle = () => {};
      let transferring = false;
      let installed = false;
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
        if (scanning) void manager?.stopDeviceScan().catch(() => {});
        scanning = false;
        clearInterval(discoveryTimer);
      }

      signal.addEventListener('abort', () => {
        active = false;
        clearTimeout(timer);
        clearTimeout(networkTimer);
        clearTimeout(activityTimer);
        stopScan();
        subscriptions.splice(0).forEach((sub) => sub.remove());
        void connecting?.cancelConnection().catch(() => {});
        detachBle();
      }, { once: true });

      function fail(message: string, retry = false) {
        if (!active) return;
        bleError = message;
        const retryDelay = installed ? 5000 : 1500;
        endAttempt(selection && retry ? retryDelay : undefined);
        bleReady = false;
        publishTransports();
        setHasLogs(false);
        setMqtt((old) => old && { ...old, link: null, tlsIssue: undefined });
        if (!lanReady) setActivityFresh(false);
        setBoard((old) => old && { ...old, install: undefined });
        if (!installed && !pendingInstall.current) setUpdating(undefined);
        if (lanReady) return;
        if (!selection) {
          setNotice(message);
          return;
        }
        if (connectedOnce) {
          setReconnecting(true);
          if (outageTimer === undefined)
            outageTimer = setTimeout(() => retrySelection(message), installed ? 20000 : 12000);
        }
      }

      function deadline(ms: number, message: string, retry = false) {
        clearTimeout(timer);
        timer = setTimeout(() => fail(message, retry), ms);
      }

      function watchNetwork(device: Device) {
        let config: ReturnType<typeof decodeNetworkConfig> | undefined;
        let configFailed = false;
        async function loadConfig(attempts = 3) {
          for (let i = 0; i < attempts && active; i++) {
            try {
              const data = await device.readCharacteristicForService(service, networkConfig);
              config = decodeNetworkConfig(toByteArray(data.value ?? ''));
              configFailed = false;
              return;
            } catch {
              if (i < attempts - 1) await new Promise((resolve) => setTimeout(resolve, 500));
            }
          }
          if (!active) return;
          config = undefined;
          configFailed = true;
        }
        async function read() {
          if (!active) throw new Error('Disconnected');
          const data = await device.readCharacteristicForService(service, network);
          return decodeNetwork(toByteArray(data.value ?? ''));
        }
        async function write(packet: Uint8Array) {
          if (!active) throw new Error('Disconnected');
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
          if (!active) return;
          if (!writing()) {
            const link = await read().then(
              (status) => status.link,
              () => null,
            );
            if (!active) return;
            const tlsIssue = link === 2 && !writing() ? await readTlsIssue() : undefined;
            if (!active) return;
            if (!writing())
              setMqtt((previous) =>
                link === null && !previous
                  ? undefined
                  : { link, tlsIssue, config, configFailed, reload, save },
              );
          }
          if (active) networkTimer = setTimeout(poll, 3000);
        }
        // Reading is queued like a write, so it never overlaps a save.
        async function refreshConfig() {
          await loadConfig(1);
          if (active) setMqtt((previous) => previous && { ...previous, config, configFailed });
        }
        const reload = () => enqueue(refreshConfig);
        async function applySettings(payload: Uint8Array) {
          const reply = await saveNetwork(payload, read, write);
          const link = reply.result === 0 ? 'applying' : reply.link;
          if (reply.result === 0) {
            if (active) setMqtt((previous) => previous && { ...previous, link, tlsIssue: undefined });
            await loadConfig();
          }
          if (active) setMqtt({ link, config, configFailed, reload, save });
          return [
            '',
            'Wait until the machine is idle.',
            'Machine could not save. Try again.',
            'Check the Wi-Fi and MQTT settings.',
          ][reply.result];
        }
        async function save(payload: Uint8Array) {
          try {
            return await enqueue(() => applySettings(payload));
          } catch {
            return 'Save not confirmed. Check Bluetooth pairing and reconnect.';
          }
        }
        void loadConfig().then(poll);
      }

      function install(device: Device, info: Board, release: Release) {
        return enqueue(() => transfer(device, info, release));
      }

      async function transfer(device: Device, info: Board, release: Release) {
        setUpdating({ phase: 'download', version: release.version });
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
          const connection = Platform.OS === 'android' ? await device.requestMTU(517) : device;
          if (!active) return;
          transferring = true;
          clearTimeout(timer);
          setUpdating({ phase: 'waiting', version: release.version });
          const transferStartedAt = performance.now();
          await uploadFirmware(
            connection,
            image,
            (progress) => {
              if (!active) return;
              if (progress.phase === 'installed' && selection) {
                pendingInstall.current = { id: selection.id, version: release.version, transferStartedAt };
              }
              setUpdating({ ...progress, version: release.version });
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
            setUpdating(undefined);
            deadline(4000, 'Machine updates stopped. Reconnect to resume.', true);
          }
        }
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
          const infoReadAt = performance.now();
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
          if (info?.protocol !== newestProtocol) return fail('Incompatible machine firmware. Use matching app and firmware versions.');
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
              if (error instanceof BleError && (
                error.attErrorCode === BleATTErrorCode.InsufficientAuthentication ||
                error.attErrorCode === BleATTErrorCode.InsufficientEncryption ||
                error.attErrorCode === BleATTErrorCode.InsufficientEncryptionKeySize
              )) return fail('Bluetooth pairing did not complete. Reconnect and accept the pairing prompt.');
              throw error;
            }
          }
          function acceptActivity(data: ReturnType<typeof decodeScaleActivity>) {
            clearTimeout(activityTimer);
            if (active && !lanReady) {
              setActivity(data);
              setActivityFresh(true);
              activityTimer = setTimeout(() => {
                if (!lanReady) setActivityFresh(false);
              }, 1500);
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
          if (Platform.OS === 'android')
            device = await device.requestMTU(247).catch(() => device);
          if (!active) return;
          if (!manager || !router) return fail('Bluetooth command connection ended. Reconnect to retry.', true);
          let send: Awaited<ReturnType<typeof openBleCommands>>;
          try {
            const ble = manager;
            send = await enqueue(() => openBleCommands(device, ble, signal));
          } catch {
            return fail('Bluetooth commands unavailable or incompatible. Check the firmware version and reconnect.');
          }
          if (!active) return;
          const commandRouter = router;
          const name = info?.name || savedMachines.current.get(id)?.name || advertisedName;
          const supportsEnrollment = info.id !== undefined
            && characteristics.some((item) => item.uuid.toLowerCase() === enrollmentCharacteristic && item.isReadable);
          async function prepareLan(peer: Device, ble: BleManager, verifiedId: string) {
            const saved = await enrollment;
            if (!active || credential || enrollmentBlocked) return;
            const confirmed = renewLan;
            renewLan = false;
            if (!supportsEnrollment) {
              if (confirmed) {
                credential = saved?.value;
                setNotice('This firmware does not support setting up Wi-Fi access over Bluetooth.');
              }
              return;
            }
            try {
              const enrolled = await updateLanEnrollment(saved, confirmed, signal,
                () => enrollLan(peer, ble, signal), (value) => saveEnrollment(verifiedId, value));
              if (open() && enrolled) {
                credential = enrolled;
                enrollmentUnreadable = false;
                setNotice((notice) => notice === enrollmentWarning ? '' : notice);
              }
            } catch (error) {
              if (!active) return;
              enrollmentBlocked = error instanceof LanEnrollmentRejected && error.reason === 'identity';
              if (confirmed && !enrollmentBlocked) credential ??= saved?.value;
              if (error instanceof LanEnrollmentRejected) setNotice(error.message);
              else if (confirmed) setNotice('Could not set up Wi-Fi access. Your previous credentials were not replaced.');
            }
          }
          const observedAt = performance.now();
          registry.observe({ id, name, transport: 'ble', address: device.id, observedAt, expiresAt: observedAt + 30000 });
          setHasLogs(!!find(logs)?.isNotifiable);
          const read = logReader();
          function initializeStatus(bytes: Uint8Array) {
            if (info) {
              const board = info;
              if ((bytes[7] === 1) !== (board.machine === 'rancilio-s27')) {
                fail('Machine information does not match its status.');
                return false;
              }
              setBoard({
                ...board,
                id: board.id === undefined ? undefined : peerId,
                name,
                infoReadAt,
                install: find(firmwareControl)?.isWritableWithResponse && find(firmwareData)?.isWritableWithoutResponse ? (release) => install(device, board, release) : undefined,
              });
            }
            if (connectedOnce && name !== savedMachines.current.get(id)?.name) rememberMachine(name);
            detachBle = commandRouter.attach('ble', id, { request: (op, bytes) => enqueue(() => send(op, bytes)), failed: () => {
              fail('Bluetooth command connection stopped. Reconnecting…', true);
            } });
            acceptActivity(initialActivity);
            bleReady = true;
            publishTransports();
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
                acceptStatus(state, 'ble', name);
                if (firstStatus) {
                  const attempt = pendingInstall.current;
                  if (attempt) {
                    if (bootedAfterTransfer(attempt.transferStartedAt, statusRequestedAt, initialStatus.uptime))
                      finishInstall(attempt, info?.firmware);
                  } else setUpdating(undefined);
                  if (manager) void prepareLan(device, manager, peerId);
                }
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
                  return setNotice('Log stream stopped. Reconnect to resume logging.');
                const batch = read(toByteArray(data.value));
                if (batch.length) {
                  const time = new Date().toTimeString().slice(0, 8);
                  const parsed = batch.map((line) => {
                    const match = logFormat.exec(line);
                    return match
                      ? { time, source: match[1], text: match[2] }
                      : { time, source: 'Other', text: line };
                  });
                  setLines((old) => [...old, ...parsed].slice(-500));
                }
              }),
            );
          if (find(network)?.isWritableWithResponse && find(networkConfig)?.isReadable) watchNetwork(device);
          subscriptions.push(device.monitorCharacteristicForService(service, scaleActivity, (error, data) => {
            if (!active || !bleReady || lanReady) return;
            try {
              if (error || !data?.value) throw new Error('Scale activity unavailable');
              acceptActivity(decodeScaleActivity(toByteArray(data.value)));
            } catch {
              setActivityFresh(false);
            }
          }));
        } catch (error) {
          if (active && gattAuthorizationRejected(error)) {
            const { message } = new LanEnrollmentRejected('unauthorized');
            if (!lanReady) setNotice(message);
            return fail(message);
          }
          fail('Could not connect. Check that no other device is connected.', true);
        }
      }

      async function startBle() {
        if (!(await allowed())) return fail('Allow Bluetooth access in Settings, then try again.');
        if (!active) return;
        const ble = (manager ??= new BleManager());
        deadline(20000, 'Bluetooth did not start. Check permissions and try again.', true);
        subscriptions.push(
          ble.onStateChange((state) => {
            if (!active || state === State.Unknown || state === State.Resetting) return;
            if (state === State.Unauthorized)
              return fail('Allow Bluetooth access in Settings, then try again.');
            if (state === State.Unsupported)
              return fail('This device does not support Bluetooth LE.');
            if (state !== State.PoweredOn) return fail('Turn on Bluetooth and try again.', true);
            if (connecting || scanning) return;
            scanning = true;
            clearTimeout(timer);
            if (!selection) discoveryTimer = setInterval(publishNearby, 1000);
            void ble
              .startDeviceScan([service], { allowDuplicates: !selection }, (error, device) => {
                if (!active || !scanning) return;
                if (error) return fail('Scan failed. Check Bluetooth permissions and try again.', true);
                const name = device?.localName ?? device?.name;
                const id = bleAdvertisedId(name);
                if (!device || !name || !id) return;
                const observedAt = performance.now();
                registry.observe({ id, name: savedMachines.current.get(id)?.name ?? name, transport: 'ble', address: device.id, observedAt, expiresAt: observedAt + 30000 });
                if (id === selection?.id) void connect(device, id, name);
              })
              .catch(() => fail('Could not start scanning. Check Bluetooth permissions.', true));
          }, true),
        );
      }
      void startBle().catch(() => fail('Could not access Bluetooth. Check device settings.'));
    });

    if (selection) {
      outageTimer = setTimeout(() => retrySelection(selection.ip
        ? 'No verified Wi-Fi connection. Check the IP address or connect over Bluetooth to enroll.'
        : bleError || (renewLan ? 'Could not find the machine over Bluetooth. Move closer and try again.'
          : 'Machine unavailable. Check its power, Wi-Fi or Bluetooth.')), 18000);
    }
    void startLan().catch(() => {});
    if (!selection?.ip || selection.attempt) bluetooth.start();
    return () => {
      lifetime.abort();
      router?.close();
      lanAbort?.abort();
      clearTimeout(lanTimer);
      clearTimeout(outageTimer);
      bluetooth.stop();
    };
  }, [request]);

  const currentBalance = settings && activity && {
    ...selectScaleObservation(activity),
    mode: settings.mode,
    programState: activity.programState,
    monitorLost: !commandsOnline || !activityFresh,
    program: edits.program,
    end: edits.endProgram,
  };
  const currentDosing = settings && activity && {
    perLitre: activity.perLitre,
    pulses: settings.mode === 0 ? settings.targets : [0, 0, 0, 0],
    group: activity.group,
    calibration: activity.calibration,
    calibrate: edits.calibrate,
    end: edits.endCalibration,
  };

  return {
    saved,
    remembered,
    restored,
    nearby,
    // Consumers key their data to this factory ID, even while the transports reconnect.
    machineId,
    transport,
    available,
    wifiFirmware: wifiFirmware?.selection === request ? wifiFirmware : undefined,
    snapshot: snapshot && {
      ...snapshot,
      groups: snapshot.groups.map((group, i) => ({ ...group,
        taring: activityFresh && activity?.groups[i]?.phase === 'taring',
        settling: activityFresh && activity?.groups[i]?.phase === 'settling',
      })),
    },
    board,
    hasLogs,
    updating,
    mqtt,
    settings,
    balance: currentBalance,
    dosing: currentDosing,
    shots: shotHistory.shots,
    historyIssue: shotHistory.issue,
    removeShot: shotHistory.remove,
    removeLegacyShot: removeArchivedShot,
    live: shotHistory.live,
    notice,
    reconnecting,
    dismiss: () => setNotice(''),
    lines,
    connection: request,
    // Mutations throw UncertainMachineWrite if the reply is lost;
    // consumers must read back the affected state before retrying.
    request: send,
    connectByIp: (machine: Machine, input: string) => {
      const ip = lanIPv4(input);
      if (!ip) setNotice('Enter an IPv4 address, for example 192.168.1.20.');
      else setRequest({ ...machine, ip });
    },
    renewLan: (machine: Machine) => {
      Alert.alert('Set up Wi-Fi access again?',
        `BrewPilot will reconnect over Bluetooth and replace this phone’s saved Wi-Fi credentials for ${machine.id}. Continue only if you’re next to that machine.`, [
          { text: 'Cancel', style: 'cancel' },
          { text: 'Replace credentials', style: 'destructive', onPress: () => setRequest({ id: machine.id, name: machine.name, renewLan: true }) },
        ]);
    },
    setRequest,
    clear: () => setLines([]),
  };
}
