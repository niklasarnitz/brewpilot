import { useCallback, useEffect, useRef, useState } from 'react';
import { Alert, PermissionsAndroid, Platform } from 'react-native';
import { BleATTErrorCode, BleError, BleManager, Device, State, Subscription } from 'react-native-ble-plx';
import { fromByteArray, toByteArray } from 'base64-js';
import * as storage from 'expo-secure-store';
import { Board, decodeInfo, Release, verifyImage } from '@/ble/firmware';
import { UpdateProgress, uploadFirmware } from '@/ble/ota';
import { commandCharacteristic, enrollLan, enrollmentCharacteristic, openBleCommands } from '@/ble/machine-commands';
import {
  backflush,
  buttons,
  calibrationPacket,
  capabilities,
  infoId,
  decode,
  decodeBackflush,
  decodeDoses,
  doses,
  dosesPacket,
  history,
  readHistory,
  decodeNetwork,
  decodeNetworkConfig,
  decodeNetworkTlsIssue,
  decodeScale,
  logReader,
  logs,
  network,
  networkConfig,
  networkTlsIssue,
  saveCycles,
  saveNetwork,
  scale,
  scaleMonitor,
  scalePacket,
  programPacket,
  type programCommands,
  waitForCommit,
  service,
  Snapshot,
  withScalePhase,
} from '@/ble/protocol';
import { bleRecovery } from '@/lib/ble-recovery';
import { machineCommands, type MachineRequest } from '@/lib/machine-commands';
import { machineDiscovery } from '@/lib/machine-discovery';
import {
  bleAdvertisedId, gattAuthorizationRejected, hardwareId, LanEnrollmentRejected,
  lanIPv4, updateLanEnrollment, type LanCredential,
} from '@/lib/machine-identity';
import { allowLan, discoverLan, lanConnection, loadEnrollment, saveEnrollment } from '@/lib/machine-lan';
import { loadShots, removeArchivedShot, saveShots } from '@/lib/shot-store';
import { shotRecorder, type LiveShot } from '@/lib/shot-recorder';
import { fromRecord, mergeShots, type Shot } from '@/lib/shots';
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

function matchesScale(mode: number, targets: number[]) {
  return (reply: ReturnType<typeof decodeScale>) =>
    reply.mode === mode && targets.every((value, i) => reply.targets[i] === value);
}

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
  const shotSession = useRef<{ id: string; recorder: ReturnType<typeof shotRecorder> }>(undefined);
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
  const [updating, setUpdating] = useState<UpdateProgress>();
  const [mqtt, setMqtt] = useState<{
    link: number | 'applying' | null;
    tlsIssue?: string;
    // Undefined on firmware that cannot report its saved settings, or when reading them failed.
    config?: ReturnType<typeof decodeNetworkConfig>;
    // The characteristic exists but its read failed. Don't replace unknown settings.
    configFailed: boolean;
    networkModes: boolean;
    // Reads the saved settings again after a failed read.
    reload: () => Promise<void>;
    save: (payload: Uint8Array) => Promise<string>;
  }>();
  const [balance, setBalance] = useState<
    ReturnType<typeof decodeScale> & {
      monitorLost: boolean;
      save: (mode: number, targets: number[]) => Promise<void>;
      // Undefined on firmware without the program-by-weight session.
      program?: (command: keyof typeof programCommands, target?: number) => Promise<void>;
      // Cancels the program-by-weight session if the machine still holds one open.
      end: () => Promise<void>;
    }
  >();
  const [wash, setWash] = useState<{
    count: number;
    save: (count: number) => Promise<void>;
    saving: boolean;
    error: string;
  }>();
  const [dosing, setDosing] = useState<
    ReturnType<typeof decodeDoses> & {
      save: (pulses: number[]) => Promise<void>;
      calibrate: (command: 'cancel' | 'arm', group: number) => Promise<void>;
      // Cancels the calibration of this group if the machine still has it armed.
      end: (group: number) => Promise<void>;
    }
  >();
  const [legacyHistory, setLegacyHistory] = useState<{ name: string; shots: Shot[] }>();
  const [live, setLive] = useState<LiveShot[]>([]);
  const [lines, setLines] = useState<LogLine[]>([]);
  const [notice, setNotice] = useState('');
  const [reconnecting, setReconnecting] = useState(false);
  const send = useCallback<MachineRequest>((operation, payload) => {
    const active = commands.current;
    if (active && active.selection === request) return active.router.request(operation, payload);
    return Promise.reject(new Error('No command connection to the selected machine'));
  }, [request]);
  const machineId = request && 'id' in request ? request.id : undefined;
  const shotHistory = useShotHistory(machineId, commandReady && !updating ? send : undefined, snapshot);

  function setRequest(next?: Request) {
    commands.current?.router.close();
    commands.current = undefined;
    wifiFirmware?.close();
    shotSession.current = undefined;
    setTransport(undefined);
    setCommandReady(false);
    setAvailable([]);
    setWifiFirmware(undefined);
    setNotice('');
    setNearby([]);
    setLines([]);
    setHasLogs(false);
    setBoard(undefined);
    setUpdating(undefined);
    setWash(undefined);
    setMqtt(undefined);
    setBalance(undefined);
    setDosing(undefined);
    setLegacyHistory(undefined);
    setLive([]);
    setSnapshot(undefined);
    setReconnecting(false);
    changeRequest(next);
  }

  useEffect(() => {
    let active = true;
    async function restore() {
      try {
        const raw = await storage.getItemAsync(savedKey);
        const legacy = raw ? null : await storage.getItemAsync('last-machine');
        if (!active) return;
        const id = bleAdvertisedId(legacy);
        const remembered: ReturnType<Discovery['remember']> = raw ? JSON.parse(raw) : {
          machines: id ? [{ id, name: legacy ?? undefined }] : [], lastSelectedId: id,
        };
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
    let bleCommandReady = false;
    let legacyShots = false;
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
    if (selection && shotSession.current?.id !== selection.id)
      shotSession.current = { id: selection.id, recorder: shotRecorder(buttons) };
    const recorder = shotSession.current?.recorder ?? shotRecorder(buttons);
    // Latest values the shot recorder and history need between notifications.
    let uptime = 0;
    let boot: number | null = null;
    let calibrating = 0;
    let list: Shot[] = [];
    let machine: string | undefined;
    // Saving rewrites the machine's rows, so it waits for the load and stops if the load failed.
    let stored: Promise<unknown> = Promise.resolve();
    let persist = false;
    let ready = () => {};
    const started = new Promise<void>((resolve) => {
      ready = resolve;
    });

    function publishTransports() {
      setAvailable([...(lanReady ? ['lan' as const] : []), ...(bleReady ? ['ble' as const] : [])]);
      setTransport(lanReady ? 'lan' : bleReady ? 'ble' : undefined);
      setCommandReady(lanReady || (bleReady && bleCommandReady));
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
      setNotice(enrollmentUnreadable ? enrollmentWarning : message);
      setNearby([]);
      setSnapshot(undefined);
      setLive([]);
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
      if (source === 'ble' && legacyShots && !lanReady && !machine) {
        // Keep pre-slice-17 history visible under its original, factory-derived key.
        const historyKey = `BrewPilot-${state.model === 'Rancilio S27' ? 'S27' : 'M29'}-${selection.id}`;
        machine = historyKey;
        stored = loadShots(historyKey).then((saved) => {
          if (!open()) return;
          persist = true;
          list = mergeShots(saved, list);
          setLegacyHistory({ name: historyKey, shots: list });
        }, () => {
          if (open()) setNotice('Could not load the shot history on this phone.');
        });
      }
      if (source === 'lan' || !lanReady) {
        setSnapshot(state);
        if (source === 'ble' && legacyShots) track(state);
      }
    }

    function dropLan() {
      lanAbort?.abort();
      detachLan();
      if (!lanReady || !open()) return;
      lanReady = false;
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
        try {
          const state = decode(await link.status());
          if (!open()) return;
          const send = await link.commands();
          if (!open()) return;
          detachLan = commandRouter.attach('lan', target.id, { request: send, failed: dropLan });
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
            const state = decode(await link.status());
            if (!open() || signal.signal.aborted) throw new Error('LAN connection ended');
            acceptStatus(state, 'lan');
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

    function store(incoming: Shot[]) {
      list = mergeShots(list, incoming);
      const name = machine;
      if (!name) return;
      stored = stored.then(async () => {
        const shots = persist ? await saveShots(name, list) : list;
        if (open()) setLegacyHistory({ name, shots });
      }).catch(() => {
        if (open()) setNotice('Could not save the shot history on this phone.');
      });
    }

    function track(state: Snapshot) {
      uptime = state.uptime;
      ready();
      const { live, finished } = recorder.status(state, Date.now(), calibrating, boot);
      if (finished.length) store(finished);
      if (live) setLive(live);
    }

    const bluetooth = bleRecovery((signal, endAttempt) => {
      let active = true;
      let scanning = false;
      let connecting: Device | undefined;
      const subscriptions: Subscription[] = [];
      let timer: ReturnType<typeof setTimeout>;
      let networkTimer: ReturnType<typeof setTimeout>;
      let discoveryTimer: ReturnType<typeof setInterval>;
      let detachBle = () => {};
      let transferring = false;
      let installed = false;
      let refreshWash: (() => Promise<void>) | undefined;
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
        stopScan();
        subscriptions.splice(0).forEach((sub) => sub.remove());
        void connecting?.cancelConnection().catch(() => {});
        detachBle();
        bleCommandReady = false;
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
        setBalance((old) => old && { ...old, grams: null, monitorLost: true });
        setWash((old) => old && { ...old, saving: false });
        setBoard((old) => old && { ...old, install: undefined });
        if (!installed) setUpdating(undefined);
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

      function watchNetwork(device: Device, features: ReturnType<typeof capabilities>, networkModes: boolean) {
        let config: ReturnType<typeof decodeNetworkConfig> | undefined;
        let configFailed = false;
        async function loadConfig(attempts = 3) {
          if (!features.networkConfig) return;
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
            const tlsIssue = link === 2 && features.networkTlsIssue && !writing() ? await readTlsIssue() : undefined;
            if (!active) return;
            if (!writing())
              setMqtt((previous) =>
                link === null && !previous
                  ? undefined
                  : { link, tlsIssue, config, configFailed, networkModes, reload, save },
              );
            if (!writing() && link === 3) await refreshWash?.();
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
          if (active) setMqtt({ link, config, configFailed, networkModes, reload, save });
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

      async function watchScale(device: Device, programmable: boolean, feed: string) {
        async function read() {
          if (!active) throw new Error('Disconnected');
          const data = await device.readCharacteristicForService(service, feed);
          return decodeScale(toByteArray(data.value ?? ''));
        }
        const save = (mode: number, targets: number[]) =>
          enqueue(async () => {
            const current = await read();
            if (!active) throw new Error('Disconnected');
            const id = (current.id % 255) + 1;
            await device.writeCharacteristicWithResponseForService(
              service,
              scale,
              fromByteArray(scalePacket(id, mode, targets)),
            );
            const reply = await waitForCommit(read, id, matchesScale(mode, targets));
            if (reply.result)
              throw new Error(
                [
                  '',
                  'Wait until the machine is idle.',
                  'Machine could not save.',
                  'Check the dose targets.',
                ][reply.result],
              );
            if (active) monitor.saved(reply);
          });
        async function run(command: keyof typeof programCommands, target: number) {
          const id = ((await read()).id % 255) + 1;
          if (!active) throw new Error('Disconnected');
          await device.writeCharacteristicWithResponseForService(
            service,
            scale,
            fromByteArray(programPacket(id, command, target)),
          );
          const reply = await waitForCommit(read, id, () => true);
          // The machine refuses a cancel only after the shot reached its target. It saves that
          // dose, and the reply's state shows it.
          if (reply.result && !(command === 'cancel' && reply.result === 1))
            throw new Error(
              ['', 'Wait for the current weight shot to finish.', '', 'Enter 1.0 to 100.0 g.'][
                reply.result
              ] || 'The machine rejected the request.',
            );
          if (active) void updateScale(reply);
        }
        const program = programmable
          ? (command: keyof typeof programCommands, target = 0) => enqueue(() => run(command, target))
          : undefined;
        // Runs after every write queued before it and asks the machine, not the screen's
        // last state, whether a session is still open.
        const end = () =>
          enqueue(async () => {
            const { programState } = await read();
            if (programState === 'open' || programState === 'armed') await run('cancel', 0);
          });
        const initial = await read();
        if (!active) return;
        sample(initial);
        const monitor = scaleMonitor(
          initial,
          (status) => setBalance({ ...status, save, program, end }),
          read,
        );
        subscriptions.push(monitor);
        async function updateScale(status?: ReturnType<typeof decodeScale>) {
          try {
            const accepted = await monitor.update(status);
            if (active && accepted) sample(accepted);
          } catch {
            if (active) setNotice('Scale status unavailable. Reconnect to retry.');
          }
        }
        try {
          subscriptions.push(
            device.monitorCharacteristicForService(service, feed, (error, data) => {
              if (!active) return;
              if (error || !data?.value) return updateScale();
              try {
                void updateScale(decodeScale(toByteArray(data.value)));
              } catch {
                void updateScale();
              }
            }),
          );
        } catch {
          void updateScale();
        }
      }

      async function loadWash(device: Device) {
        let saving = false;
        let saveVersion = 0;
        async function read() {
          if (!active) throw new Error('Disconnected');
          const data = await device.readCharacteristicForService(service, backflush);
          return decodeBackflush(toByteArray(data.value ?? ''));
        }
        async function save(count: number) {
          if (!active) return;
          saving = true;
          saveVersion++;
          setWash({ count: committed, saving, save, error: '' });
          let error = '';
          try {
            await enqueue(async () => {
              const reply = await saveCycles(count, read, async (packet) => {
                if (!active) throw new Error('Disconnected');
                await device.writeCharacteristicWithResponseForService(
                  service,
                  backflush,
                  fromByteArray(packet),
                );
              });
              committed = reply.count;
              error = [
                '',
                'Wait until the machine is idle.',
                'Machine could not save. Try again.',
                'Invalid cycle count.',
              ][reply.result];
            });
          } catch {
            error = 'Save not confirmed. Check Bluetooth pairing and reconnect.';
          }
          saving = false;
          if (active) setWash({ count: committed, saving, save, error });
        }
        let committed = (await read()).count;
        if (active) setWash({ count: committed, saving, save, error: '' });
        refreshWash = async () => {
          // A local save can start and finish while the Home Assistant refresh is in flight.
          const version = saveVersion;
          const status = await read().catch(() => undefined);
          if (!active || writing() || version !== saveVersion || !status || status.count === committed)
            return;
          committed = status.count;
          setWash((old) => old && { ...old, count: status.count });
        };
      }

      function sample(status: ReturnType<typeof decodeScale>) {
        if (!legacyShots || lanReady) return;
        const shots = recorder.sample(status, Date.now());
        if (shots) setLive(shots);
      }

      async function watchDoses(device: Device) {
        async function read() {
          if (!active) throw new Error('Disconnected');
          const data = await device.readCharacteristicForService(service, doses);
          return decodeDoses(toByteArray(data.value ?? ''));
        }
        function publish(status: ReturnType<typeof decodeDoses>) {
          calibrating =
            status.calibration === 'running' || status.calibration === 'settling' ? status.group : 0;
          setDosing({ ...status, save, calibrate, end });
        }
        async function run(
          packet: (id: number) => Uint8Array,
          matches: (reply: ReturnType<typeof decodeDoses>) => boolean,
          messages: string[],
        ) {
          const id = ((await read()).id % 255) + 1;
          if (!active) throw new Error('Disconnected');
          await device.writeCharacteristicWithResponseForService(
            service,
            doses,
            fromByteArray(packet(id)),
          );
          const reply = await waitForCommit(read, id, matches);
          if (reply.result) throw new Error(messages[reply.result]);
          if (active) publish(reply);
        }
        const send = (...args: Parameters<typeof run>) => enqueue(() => run(...args));
        const save = (pulses: number[]) =>
          send(
            (id) => dosesPacket(id, pulses),
            (r) => pulses.every((p, i) => r.pulses[i] === p),
            [
              '',
              'Wait until the machine is idle and no dose is being programmed.',
              'Machine could not save.',
              'Machine rejected the doses. Check for a firmware update.',
            ],
          );
        const calibration = (command: 'cancel' | 'arm') => [
          '',
          command === 'arm'
            ? 'Wait until the machine is idle and no weight shot or program by weight runs.'
            : 'The bowl is full. The machine is saving the calibration.',
          'Machine could not save.',
          command === 'arm'
            ? 'This group has no flow meter or is not active.'
            : 'The machine rejected the request.',
        ];
        const calibrate = (command: 'cancel' | 'arm', group: number) =>
          send((id) => calibrationPacket(id, command, group), () => true, calibration(command));
        // Runs after every write queued before it and asks the machine, not the screen's
        // last state, whether this group is still armed.
        const end = (group: number) =>
          enqueue(async () => {
            const current = await read();
            if (current.calibration !== 'armed' || current.group !== group) return;
            await run((id) => calibrationPacket(id, 'cancel', group), () => true, calibration('cancel'));
          });
        const initial = await read();
        if (!active) return;
        publish(initial);
        subscriptions.push(
          device.monitorCharacteristicForService(service, doses, (error, data) => {
            if (!active || error || !data?.value) return;
            try {
              publish(decodeDoses(toByteArray(data.value)));
            } catch {
              // Keep the last valid status.
            }
          }),
        );
      }

      // Fetches all records on connect (the cursor starts at 0) and the new ones on each notify.
      async function watchHistory(device: Device) {
        let cursor = 0;
        let fetching = false;
        let again = false;
        async function read() {
          if (!active) throw new Error('Disconnected');
          const data = await device.readCharacteristicForService(service, history);
          return toByteArray(data.value ?? '');
        }
        async function write(packet: Uint8Array) {
          if (!active) throw new Error('Disconnected');
          await device.writeCharacteristicWithResponseForService(
            service,
            history,
            fromByteArray(packet),
          );
        }
        async function pull() {
          if (fetching) {
            again = true;
            return;
          }
          fetching = true;
          try {
            do {
              again = false;
              const page = await readHistory(read, write, cursor);
              if (!active) return;
              boot = page.boot;
              const now = { ms: Date.now(), boot: page.boot, uptime };
              if (page.records.length) {
                cursor = page.records.at(-1)!.seq;
                store(page.records.map((record) => fromRecord(record, now)));
              }
            } while (again && active);
          } finally {
            fetching = false;
          }
        }
        await started;
        if (!active) return;
        // Subscribe before the first read, so a shot that ends during it still triggers a pull.
        subscriptions.push(
          device.monitorCharacteristicForService(service, history, (error, data) => {
            if (!active || error || !data?.value) return;
            void pull().catch(() => {
              if (active) setNotice('Could not read the latest shot. Reconnect to retry.');
            });
          }),
        );
        await pull();
      }

      function watchLegacyHistory(device: Device, supported: boolean) {
        if (!legacyShots || !supported) return;
        void watchHistory(device).catch(() => {
          if (active) setNotice('Shot history unavailable. Reconnect to retry.');
        });
      }

      function install(device: Device, info: Board, release: Release) {
        if (info.protocol >= 2 && !release.signatureUrl)
          return Promise.reject(new Error('This release is not signed, so the machine would refuse it.'));
        return enqueue(() => transfer(device, info, release));
      }

      async function transfer(device: Device, info: Board, release: Release) {
        setUpdating({ phase: 'download' });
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
          const md5 = verifyImage(info, release, image);
          const signature = release.signatureUrl ? await get(release.signatureUrl) : undefined;
          if (!active) return;
          const connection = Platform.OS === 'android' ? await device.requestMTU(517) : device;
          if (!active) return;
          transferring = true;
          clearTimeout(timer);
          setUpdating({ phase: 'waiting' });
          await uploadFirmware(
            connection,
            image,
            (progress) => {
              if (active) setUpdating(progress);
            },
            signal,
            { protocol: info.protocol, md5, signature },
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
              // Still allow the protected read to trigger pairing before rejecting unreadable Info.
            }
          }
          if (!active) return;
          // Older Info has no ID. Only those boards use the fixed BLE locator as the ID.
          const peerId = info?.id === undefined ? id : hardwareId(info.id);
          if (peerId !== id) return fail('Bluetooth identity changed. Scan for the machine again.');
          const features = capabilities(characteristics, info?.protocol);
          if (characteristics.some((item) => item.uuid.toLowerCase() === features.statusFeed && item.isReadable)) {
            try {
              await device.readCharacteristicForService(service, features.statusFeed);
            } catch (error) {
              if (error instanceof BleError && (
                error.attErrorCode === BleATTErrorCode.InsufficientAuthentication ||
                error.attErrorCode === BleATTErrorCode.InsufficientEncryption ||
                error.attErrorCode === BleATTErrorCode.InsufficientEncryptionKeySize
              )) return fail('Bluetooth pairing did not complete. Reconnect and accept the pairing prompt.');
              throw error;
            }
          }
          if (!active) return;
          if (hasInfo && !info) return fail('Machine information unavailable. Reconnect to retry.', true);
          if (info && info.protocol >= 3 && Platform.OS === 'android')
            device = await device.requestMTU(247).catch(() => device);
          if (!active) return;
          const name = info?.name || savedMachines.current.get(id)?.name || advertisedName;
          const supportsEnrollment = info?.protocol === 3 && info.id !== undefined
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
          legacyShots = !info || info.protocol < 3;
          setHasLogs(features.logs);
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
                install: features.ota ? (release) => install(device, board, release) : undefined,
              });
            }
            if (connectedOnce && name !== savedMachines.current.get(id)?.name) rememberMachine(name);
            bleReady = true;
            publishTransports();
            setUpdating(undefined);
            return true;
          }
          let first = true;
          subscriptions.push(
            device.monitorCharacteristicForService(service, features.statusFeed, (error, data) => {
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
                if (firstStatus && manager) void prepareLan(device, manager, peerId);
                if (!transferring) deadline(4000, 'Machine updates stopped. Reconnect to resume.', true);
              } catch {
                fail('Unsupported machine data. Check the firmware version.');
              }
            }),
          );
          if (features.logs)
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
          if (features.network) watchNetwork(device, features, info?.networkModes === true);
          if (features.scale)
            void watchScale(device, features.program, features.scaleFeed).catch(() => {
              if (active) setNotice('Scale status unavailable. Reconnect to retry.');
            });
          if (features.backflush)
            void loadWash(device).catch(() => {
              if (active) setNotice('Backflush settings unavailable. Check the firmware version.');
            });
          if (features.doses)
            void watchDoses(device).catch(() => {
              if (active) setNotice('Dose settings unavailable. Reconnect to retry.');
            });
          watchLegacyHistory(device, features.history);
          if (info?.protocol === 3 && manager && router) {
            const ble = manager;
            const has = (uuid: string) => characteristics.some((item) => item.uuid.toLowerCase() === uuid && item.isReadable);
            if (has(commandCharacteristic)) {
              void enqueue(() => openBleCommands(device, ble, signal)).then((send) => {
                if (!active) return;
                detachBle = router.attach('ble', peerId, { request: (op, bytes) => enqueue(() => send(op, bytes)), failed: () => {
                  fail('Bluetooth command connection stopped. Reconnecting…', true);
                } });
                bleCommandReady = true;
                if (bleReady) setCommandReady(true);
              }).catch(() => {
                if (active && !lanReady) setNotice('Bluetooth commands unavailable. Reconnect to retry.');
              });
            }
          }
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

  const legacyConnection = transport === 'ble' && (!board || board.protocol < 3);
  const shownLegacy = legacyConnection || !transport ? legacyHistory : undefined;
  async function removeLegacyShot(name: string, key: string) {
    await removeArchivedShot(name, key);
    setLegacyHistory((old) => old?.name === name ? { ...old, shots: old.shots.filter((shot) => shot.key !== key) } : old);
  }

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
    snapshot: snapshot && withScalePhase(snapshot, balance?.monitorLost ? undefined : balance, dosing),
    board,
    hasLogs,
    updating,
    mqtt,
    balance,
    wash,
    dosing,
    shots: shownLegacy?.shots ?? shotHistory.shots,
    historyIssue: shotHistory.issue,
    removeShot: shownLegacy ? (key: string) => removeLegacyShot(shownLegacy.name, key) : shotHistory.remove,
    removeLegacyShot,
    live: legacyConnection ? live : shotHistory.live,
    notice,
    reconnecting,
    dismiss: () => setNotice(''),
    lines,
    connection: request,
    // Protocol 3 operations. Mutations throw UncertainMachineWrite if the reply is lost;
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
