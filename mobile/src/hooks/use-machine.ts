import { useEffect, useState } from 'react';
import { PermissionsAndroid, Platform } from 'react-native';
import { BleATTErrorCode, BleError, BleManager, Device, State, Subscription } from 'react-native-ble-plx';
import { fromByteArray, toByteArray } from 'base64-js';
import * as storage from 'expo-secure-store';
import { Board, decodeInfo, Release, verifyImage } from '@/ble/firmware';
import { UpdateProgress, uploadFirmware } from '@/ble/ota';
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
  machineName,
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
  telemetry,
  withScalePhase,
} from '@/ble/protocol';
import { loadShots, saveShots } from '@/lib/shot-store';
import { shotRecorder, type LiveShot } from '@/lib/shot-recorder';
import { fromRecord, mergeShots, type Shot } from '@/lib/shots';

type Machine = { name: string; device: Device };
// attempt counts automatic reconnects after a connected machine was lost.
type Request = { scan: true } | { name: string; device?: Device; attempt?: number };
// Firmware lines read "[SOURCE] [task] message" (src/Log.cpp).
export type LogLine = { time: string; source: string; text: string };
const logFormat = /^\[([^\]]+)\] \[[^\]]*\] (.*)$/;
const maxAttempts = 4;
const savedKey = 'last-machine';
let manager: BleManager | undefined;

function matchesScale(mode: number, targets: number[]) {
  return (reply: ReturnType<typeof decodeScale>) =>
    reply.mode === mode && targets.every((value, i) => reply.targets[i] === value);
}

function addNearby(machine: Machine) {
  return (old: Machine[]) =>
    old.some((item) => item.name === machine.name) ? old : [...old, machine];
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
  const [saved, setSaved] = useState<string | null>(null);
  const [request, changeRequest] = useState<Request>();
  const [nearby, setNearby] = useState<Machine[]>([]);
  const [matched, setMatched] = useState<string>();
  const [snapshot, setSnapshot] = useState<Snapshot>();
  const [hasLogs, setHasLogs] = useState(false);
  const [board, setBoard] = useState<
    Board & { name: string; install?: (release: Release) => Promise<void> }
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
  const [shots, setShots] = useState<Shot[]>([]);
  const [live, setLive] = useState<LiveShot[]>([]);
  const [lines, setLines] = useState<LogLine[]>([]);
  const [notice, setNotice] = useState('');
  const [reconnecting, setReconnecting] = useState(false);

  function setRequest(next?: Request) {
    setNotice('');
    setNearby([]);
    setMatched(next && 'device' in next && next.device ? next.name : undefined);
    setLines([]);
    setHasLogs(false);
    setBoard(undefined);
    setUpdating(undefined);
    setWash(undefined);
    setMqtt(undefined);
    setBalance(undefined);
    setDosing(undefined);
    setShots([]);
    setLive([]);
    setSnapshot(undefined);
    setReconnecting(false);
    changeRequest(next);
  }

  useEffect(() => {
    storage
      .getItemAsync(savedKey)
      .then((name) => {
        if (name && machineName.test(name)) setSaved(name);
      })
      .catch(() => setNotice('Could not load your last machine. Scan to connect.'));
  }, []);

  useEffect(() => {
    if (!request) return;
    const current: Request = request;
    let active = true;
    let scanning = false;
    let connecting: Device | undefined;
    const subscriptions: Subscription[] = [];
    let timer: ReturnType<typeof setTimeout>;
    let networkTimer: ReturnType<typeof setTimeout>;
    // Writes run one at a time, in order, so a cancel waits for the write in flight.
    let pending = 0;
    let tail: Promise<unknown> = Promise.resolve();
    const writing = () => pending > 0;
    const session = new AbortController();
    let transferring = false;
    let installed = false;
    let refreshWash: (() => Promise<void>) | undefined;
    let connectedName: string | undefined;
    const recorder = shotRecorder(buttons);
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
    }
    // A retryable failure of a connected machine keeps its last state on screen and
    // scans for it again, up to maxAttempts times.
    function fail(message: string, retry = false) {
      if (!active) return;
      active = false;
      // A shot in progress cannot be followed across a reconnect.
      setLive([]);
      const name = connectedName ?? ('name' in current ? current.name : undefined);
      const attempt = !connectedName && 'attempt' in current ? (current.attempt ?? 0) : 0;
      if (retry && name && (connectedName || attempt > 0) && attempt < maxAttempts) {
        // Drop what belongs to the dead session. Its writes can no longer finish.
        setReconnecting(true);
        setWash((old) => old && { ...old, saving: false });
        if (!installed) setUpdating(undefined);
        setBalance((old) => old && { ...old, grams: null, monitorLost: true });
        changeRequest({ name, attempt: attempt + 1 });
        return;
      }
      setReconnecting(false);
      setNotice(message);
      setMatched(undefined);
      setNearby([]);
      setSnapshot(undefined);
      changeRequest(undefined);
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

    function store(incoming: Shot[]) {
      list = mergeShots(list, incoming);
      setShots(list);
      const name = machine;
      if (name)
        stored = stored.then(() => (persist ? saveShots(name, list) : undefined)).catch(() => {
          if (active) setNotice('Could not save the shot history on this phone.');
        });
    }

    function sample(status: ReturnType<typeof decodeScale>) {
      const shots = recorder.sample(status, Date.now());
      if (shots) setLive(shots);
    }

    function track(state: Snapshot) {
      uptime = state.uptime;
      ready();
      const { live, finished } = recorder.status(state, Date.now(), calibrating, boot);
      if (finished.length) store(finished);
      if (live) setLive(live);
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

    function install(device: Device, info: Board, release: Release) {
      if (info.protocol >= 2 && !release.signatureUrl)
        return Promise.reject(new Error('This release is not signed, so the machine would refuse it.'));
      return enqueue(() => transfer(device, info, release));
    }

    async function transfer(device: Device, info: Board, release: Release) {
      setUpdating({ phase: 'download' });
      const download = new AbortController();
      const stop = () => download.abort();
      session.signal.addEventListener('abort', stop);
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
          session.signal,
          { protocol: info.protocol, md5, signature },
        );
        installed = true;
        if (active) {
          deadline(30000, 'Firmware installed. Reconnect after the machine restarts.', true);
        }
      } finally {
        clearTimeout(timeout);
        session.signal.removeEventListener('abort', stop);
        if (active && !installed) {
          transferring = false;
          setUpdating(undefined);
          deadline(4000, 'Machine updates stopped. Reconnect to resume.', true);
        }
      }
    }

    async function connect({ device, name }: Machine) {
      stopScan();
      connecting = device;
      setMatched(name);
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
        let info: Board | undefined;
        if (characteristics.some((item) => item.uuid.toLowerCase() === infoId && item.isReadable)) {
          try {
            const value = await device.readCharacteristicForService(service, infoId);
            info = decodeInfo(toByteArray(value.value ?? ''), name);
          } catch {
            if (active) setNotice('Machine information unavailable. Reconnect to retry.');
          }
        }
        // The discovered characteristic can trigger OS pairing even if public Info could not be decoded.
        if (active && characteristics.some((item) => item.uuid.toLowerCase() === telemetry && item.isReadable)) {
          try {
            await device.readCharacteristicForService(service, telemetry);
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
        const features = capabilities(characteristics, info?.protocol);
        setHasLogs(features.logs);
        const read = logReader();
        let first = true;
        subscriptions.push(
          device.monitorCharacteristicForService(service, telemetry, (error, data) => {
            if (!active) return;
            if (installed && error) return disconnected();
            if (error || !data?.value)
              return fail('State unavailable. Check the BLE firmware version.', !first);
            try {
              const bytes = toByteArray(data.value);
              const state = decode(bytes);
              if (first) {
                first = false;
                if (info) {
                  const board = info;
                  if ((bytes[7] === 1) !== (board.machine === 'rancilio-s27'))
                    return fail('Machine information does not match its status.');
                  setBoard({
                    ...board,
                    name,
                    install: features.ota
                      ? (release) => install(device, board, release)
                      : undefined,
                  });
                }
                connectedName = name;
                setReconnecting(false);
                setUpdating(undefined);
                setNotice('');
                setSaved(name);
                storage.setItemAsync(savedKey, name).catch(() => {
                  if (active) setNotice('Could not save this machine for next time.');
                });
              }
              setSnapshot(state);
              track(state);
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
        machine = name;
        stored = loadShots(name).then(
          (saved) => {
            if (!active) return;
            persist = true;
            list = mergeShots(saved, list);
            setShots(list);
          },
          () => {
            if (active) setNotice('Could not load the shot history on this phone.');
          },
        );
        if (features.history)
          void watchHistory(device).catch(() => {
            if (active) setNotice('Shot history unavailable. Reconnect to retry.');
          });
      } catch {
        fail('Could not connect. Check that no other device is connected.', true);
      }
    }

    async function start(request: Request) {
      if (!(await allowed())) return fail('Allow Bluetooth access in Settings, then try again.');
      if (!active) return;
      const ble = (manager ??= new BleManager());
      deadline(20000, 'Bluetooth did not start. Check permissions and try again.');
      subscriptions.push(
        ble.onStateChange((state) => {
          if (!active || state === State.Unknown || state === State.Resetting) return;
          if (state === State.Unauthorized)
            return fail('Allow Bluetooth access in Settings, then try again.');
          if (state === State.Unsupported)
            return fail('This device does not support Bluetooth LE.');
          if (state !== State.PoweredOn) return fail('Turn on Bluetooth and try again.');
          if (connecting || scanning) return;
          if ('device' in request && request.device)
            return void connect({ name: request.name, device: request.device });
          scanning = true;
          let discovered = false;
          deadline(
            12000,
            'Scan finished. Make sure the machine is on and running BLE firmware.',
            'name' in request,
          );
          void ble
            .startDeviceScan([service], null, (error, device) => {
              if (!active || !scanning) return;
              if (error) return fail('Scan failed. Check Bluetooth permissions and try again.');
              const name = device?.localName ?? device?.name;
              if (!device || !name || !machineName.test(name)) return;
              if ('name' in request) {
                if (name === request.name) void connect({ name, device });
              } else {
                if (!discovered) {
                  discovered = true;
                  clearTimeout(timer);
                  timer = setTimeout(stopScan, 8000);
                }
                setNearby(addNearby({ name, device }));
              }
            })
            .catch(() => fail('Could not start scanning. Check Bluetooth permissions.'));
        }, true),
      );
    }
    void start(request).catch(() => fail('Could not access Bluetooth. Check device settings.'));
    return () => {
      active = false;
      session.abort();
      clearTimeout(timer);
      clearTimeout(networkTimer);
      stopScan();
      subscriptions.forEach((sub) => sub.remove());
      void connecting?.cancelConnection().catch(() => {});
    };
  }, [request]);

  return {
    saved,
    nearby,
    matched,
    snapshot: snapshot && withScalePhase(snapshot, balance?.monitorLost ? undefined : balance, dosing),
    board,
    hasLogs,
    updating,
    mqtt,
    balance,
    wash,
    dosing,
    shots,
    live,
    notice,
    reconnecting,
    dismiss: () => setNotice(''),
    lines,
    request,
    setRequest,
    clear: () => setLines([]),
  };
}
