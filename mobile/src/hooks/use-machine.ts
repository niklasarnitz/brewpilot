import * as storage from 'expo-secure-store';
import { useCallback, useEffect, useRef, useState } from 'react';
import { PermissionsAndroid, Platform } from 'react-native';
import { BleManager } from 'react-native-ble-plx';
import { type ConnectedBoard, type LogLine, MachineConnection } from '@/ble/machine-connection';
import { type decodeScaleActivity, machineCommands, type MachineSettings, selectScaleObservation } from '@/ble/machine-settings';
import type { UpdateProgress } from '@/ble/ota';
import type { Snapshot } from '@/ble/protocol';
import type { NetworkStatus } from '@/ble/watch-network';
import { leaveGuard } from '@/hooks/use-leave-guard';
import { useShotHistory } from '@/hooks/use-shot-history';
import { bleInstall } from '@/lib/ble-install';
import { bleRecovery } from '@/lib/ble-recovery';
import { createCommandRouter, type MachineRequest } from '@/lib/machine-commands';
import { machineDiscovery } from '@/lib/machine-discovery';
import type { Machine } from '@/lib/machine-identity';
import { pendingDisarms } from '@/lib/program-progress';
import { type Pulls, trackPulls } from '@/lib/pulls';

type Request = (Machine & { attempt?: number }) | { scan: true };
type Discovery = ReturnType<typeof machineDiscovery>;
const maxAttempts = 4;
const savedKey = 'machine-discovery-v3';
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
  const commands = useRef<{ router: ReturnType<typeof createCommandRouter>; selection: Request }>(undefined);
  const [saved, setSaved] = useState<Machine>();
  const [remembered, setRemembered] = useState<Machine[]>([]);
  const [restored, setRestored] = useState(false);
  const [request, changeRequest] = useState<Request>();
  const [nearby, setNearby] = useState<ReturnType<Discovery['nearby']>>([]);
  const [connected, setConnected] = useState(false);
  const [snapshot, setSnapshot] = useState<Snapshot>();
  const [pulls, setPulls] = useState<Pulls>();
  const [hasLogs, setHasLogs] = useState(false);
  const [board, setBoard] = useState<ConnectedBoard>();
  const [updating, setUpdating] = useState<UpdateProgress & { version: string }>();
  const [installNotice, setInstallNotice] = useState('');
  const [installation] = useState(() => bleInstall((failure) => {
    setUpdating(undefined);
    setInstallNotice(failure);
  }));
  // Undefined until it is read, null if the machine offers no network settings.
  const [mqtt, setMqtt] = useState<NetworkStatus | null>();
  const [lines, setLines] = useState<LogLine[]>([]);
  const [notice, setNotice] = useState('');
  // The shown state is out of date.
  const [reconnecting, setReconnecting] = useState(false);
  // Why the app stopped reconnecting, while pages stay open for their unsaved input.
  const [offline, setOffline] = useState('');
  const send = useCallback<MachineRequest>((operation, payload) => {
    const active = commands.current;
    if (active && active.selection === request) return active.router.request(operation, payload);
    return Promise.reject(new Error('No command connection to the selected machine'));
  }, [request]);
  const machineId = request && 'id' in request ? request.id : undefined;
  const commandsOnline = connected && !updating;
  const [settings, setSettings] = useState<MachineSettings>();
  const [settingsFresh, setSettingsFresh] = useState(false);
  const [activity, setActivity] = useState<ReturnType<typeof decodeScaleActivity>>();
  const [activityFresh, setActivityFresh] = useState(false);
  const shotHistory = useShotHistory(machineId, commandsOnline ? send : undefined, snapshot, activity);
  const [disarms] = useState(pendingDisarms);
  const program = useCallback<ReturnType<typeof machineCommands>['teach']>((command, target, owner) => {
    if (machineId && command === 'arm' && owner) disarms.rearm(machineId, owner);
    return machineCommands(send).teach(command, target, owner);
  }, [disarms, machineId, send]);

  const rememberMachine = useCallback((id: string, name: string, board?: ConnectedBoard) => {
    let model = savedMachines.current.get(id)?.model;
    if (board) model = board.machine === 'rancilio-s27' ? 'S27' : 'M29';
    const machine: Machine = { id, name, model };
    savedMachines.current.set(id, machine);
    const machines = [...savedMachines.current.values()];
    setSaved(machine);
    setRemembered(machines);
    void storage.setItemAsync(savedKey, JSON.stringify({ machines, lastSelectedId: id })).catch(() => {
      setNotice('Could not save this machine for next time.');
    });
  }, []);
  // Other phones and Home Assistant can change the name too.
  const nameRead = useCallback((name: string) => {
    if (machineId && name !== savedMachines.current.get(machineId)?.name) rememberMachine(machineId, name);
  }, [machineId, rememberMachine]);

  useEffect(() => installation.cancel, [installation]);

  useEffect(() => {
    if (!commandsOnline) return;
    const machineApi = machineCommands(send);
    let active = true;
    let timer: ReturnType<typeof setTimeout>;
    async function poll() {
      const data = await machineApi.settings().catch(() => undefined);
      if (!active) return;
      setSettingsFresh(!!data);
      if (data) setSettings(data);
      timer = setTimeout(() => void poll(), 1000);
    }
    void poll();
    return () => { active = false; clearTimeout(timer); setSettingsFresh(false); };
  }, [commandsOnline, send]);

  const setRequest = useCallback((next?: Request) => {
    commands.current?.router.close();
    commands.current = undefined;
    setConnected(false);
    setNotice('');
    setNearby([]);
    setLines([]);
    setHasLogs(false);
    setBoard(undefined);
    installation.cancel();
    setInstallNotice('');
    setUpdating(undefined);
    setMqtt(undefined);
    setSettings(undefined);
    setActivity(undefined);
    setActivityFresh(false);
    setSnapshot(undefined);
    setPulls(undefined);
    setReconnecting(false);
    setOffline('');
    changeRequest(next);
  }, [installation]);
  // Unlike setRequest, keeps what the pages show.
  const retry = useCallback(() => {
    setOffline('');
    changeRequest((old) => old && 'id' in old ? { ...old, attempt: 1 } : old);
  }, []);
  const dismissNotice = useCallback(() => setNotice(''), []);
  const dismissInstallNotice = useCallback(() => setInstallNotice(''), []);
  const clear = useCallback(() => setLines([]), []);

  useEffect(() => {
    let active = true;
    async function restore() {
      try {
        const raw = await storage.getItemAsync(savedKey);
        if (!active) return;
        if (!raw) return;
        const remembered = JSON.parse(raw) as { lastSelectedId?: string; machines: Machine[] };
        discovery.current = machineDiscovery(remembered.machines);
        savedMachines.current = new Map(remembered.machines.map((machine) => [machine.id, machine]));
        setRemembered([...savedMachines.current.values()]);
        // Earlier app versions stored a Wi-Fi access key for each machine.
        for (const { id } of remembered.machines) void storage.deleteItemAsync(`lan-v3.${id}`).catch(() => {});
        setSaved(remembered.machines.find((machine) => machine.id === remembered.lastSelectedId));
      } catch {
        if (active) setNotice('Could not load your last machine. Search to connect.');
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
    let connectedOnce = false;
    let bleError = '';
    let outageTimer: ReturnType<typeof setTimeout> | undefined;
    const router = selection && createCommandRouter(selection.id);
    if (router) commands.current = { selection: current, router };

    function setReady(ready: boolean) {
      bleReady = ready;
      setConnected(ready);
    }

    function retrySelection(message: string) {
      if (!open() || bleReady) return;
      router?.close();
      const attempt = connectedOnce ? 0 : selection?.attempt ?? 0;
      if (selection && (connectedOnce || attempt > 0) && attempt < maxAttempts) {
        setReconnecting(true);
        changeRequest({ ...selection, attempt: attempt + 1 });
        return;
      }
      if (selection) installation.exhausted(selection.id);
      if (leaveGuard.active()) {
        bluetooth.stop();
        setOffline(message);
        return;
      }
      setReconnecting(false);
      setNotice(message);
      setNearby([]);
      setSettings(undefined);
      setSnapshot(undefined);
      changeRequest(undefined);
    }

    function publishNearby() {
      if (!selection && open()) setNearby(registry.nearby(performance.now()).map((found) => savedMachines.current.get(found.id) ?? found));
    }

    function acceptStatus(state: Snapshot) {
      if (!selection || !open()) return;
      if (!connectedOnce) {
        connectedOnce = true;
        setNotice('');
      }
      clearTimeout(outageTimer);
      outageTimer = undefined;
      setReconnecting(false);
      const now = Date.now();
      setPulls((last) => trackPulls(last, state.groups, now));
      setSnapshot(state);
    }

    const bluetooth = bleRecovery((signal, endAttempt) => new MachineConnection(signal, {
      selection,
      platform: { android: Platform.OS === 'android', allowed, manager: () => (manager ??= new BleManager()) },
      router,
      installation,
      knownName: (id) => savedMachines.current.get(id)?.name,
      on: {
        scanning: publishNearby,
        seen: (id, name) => registry.observe(id, name, performance.now() + 30_000),
        hasLogs: setHasLogs,
        ready(board) {
          setBoard(board);
          if (selection && (!connectedOnce || board.name !== savedMachines.current.get(selection.id)?.name))
            rememberMachine(selection.id, board.name, board);
          setReady(true);
        },
        updateOnly(board) {
          clearTimeout(outageTimer);
          outageTimer = undefined;
          connectedOnce = true;
          if (selection) rememberMachine(selection.id, board.name, board);
          setNotice('');
          setReconnecting(false);
          setSettings(undefined);
          setSnapshot(undefined);
          setBoard(board);
        },
        status: acceptStatus,
        activity(data) {
          if (router) void disarms.reconcile(router.machineId, data, send);
          setActivity(data);
          setActivityFresh(true);
        },
        activityLost: () => setActivityFresh(false),
        lines: (added) => setLines((old) => [...old, ...added].slice(-500)),
        network: setMqtt,
        installing(progress) {
          if (progress?.phase === 'download') setInstallNotice('');
          setUpdating(progress);
        },
        notice: setNotice,
        failed(message, { retry, installed }) {
          bleError = message;
          const retryDelay = installed ? 5000 : 1500;
          endAttempt(selection && retry ? retryDelay : undefined);
          setReady(false);
          setMqtt((old) => old && { ...old, link: null, tlsIssue: undefined });
          setActivityFresh(false);
          setBoard((old) => old && { ...old, install: undefined });
          if (!installed && !installation.pending) setUpdating(undefined);
          if (!selection) {
            setNotice(message);
            return;
          }
          if (connectedOnce) {
            setReconnecting(true);
            if (outageTimer === undefined)
              outageTimer = setTimeout(() => retrySelection(message), installed ? 20_000 : 12_000);
          }
        },
      },
    }).start());

    if (selection) {
      outageTimer = setTimeout(() => retrySelection(
        bleError || 'Could not find the machine over Bluetooth. Check its power or move closer.'), 18_000);
    }
    bluetooth.start();
    return () => {
      lifetime.abort();
      router?.close();
      clearTimeout(outageTimer);
      bluetooth.stop();
    };
  }, [request, installation, rememberMachine, disarms, send]);

  const currentBalance = settings && activity && {
    ...selectScaleObservation(activity),
    groups: activity.groups,
    mode: settings.mode,
    programState: activity.programState,
    programOwner: activity.programOwner,
    monitorLost: !commandsOnline || !activityFresh,
    program,
    end: (owner: number) => { if (machineId) void disarms.end(machineId, owner, send); },
  };

  return {
    // Also the connected machine, with its current name.
    saved,
    nameRead,
    remembered,
    restored,
    nearby,
    // Consumers key their data to this factory ID, even while the machine reconnects.
    machineId,
    connected,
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
    settingsFresh,
    balance: currentBalance,
    shots: shotHistory.shots,
    missingShots: shotHistory.missing,
    readShotCurve: shotHistory.readCurve,
    historyIssue: shotHistory.issue,
    removeShot: shotHistory.remove,
    pulls: pulls?.pulls ?? [],
    washPhases: pulls?.phases ?? [],
    live: shotHistory.live,
    finishedShots: shotHistory.finished,
    closeFinishedShot: shotHistory.closeFinished,
    notice,
    installNotice,
    reconnecting,
    offline,
    retry,
    dismissNotice,
    dismissInstallNotice,
    lines,
    connection: request,
    // Mutations throw UncertainMachineWrite if the reply is lost;
    // consumers must read back the affected state before retrying.
    request: send,
    setRequest,
    clear,
  };
}
