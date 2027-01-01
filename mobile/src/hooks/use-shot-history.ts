import { useCallback, useEffect, useEffectEvent, useMemo, useRef, useState } from 'react';
import type { decodeScaleActivity } from '@/ble/machine-settings';
import { buttons, type Snapshot } from '@/ble/protocol';
import type { MachineRequest } from '@/lib/machine-commands';
import { applyShotChanges, listShots, type StoredShot } from '@/lib/shot-history';
import { openShotHistory } from '@/lib/shot-store';
import { shotSync } from '@/lib/shot-sync';
import type { FinishedShot, LiveShot } from '@/lib/shots';

type State = { finished: FinishedShot[]; issue: string; live: LiveShot[]; machineId: string; stored: StoredShot[] };

// The selected hardware ID outlives a command link or a pause for OTA.
export function useShotHistory(
  machineId?: string, request?: MachineRequest, snapshot?: Snapshot, activity?: ReturnType<typeof decodeScaleActivity>,
) {
  const [state, setState] = useState<State>();
  const [closed, setClosed] = useState<string[]>([]);
  const watching = useRef<ReturnType<typeof shotSync>>(undefined);
  const pollNow = useRef<() => void>(undefined);
  const current = useEffectEvent(() => ({ machineId, request, snapshot }));

  useEffect(() => {
    if (activity) watching.current?.settle(activity.groups, Date.now());
  }, [activity]);

  // Shows a shot right when it ends, not at the next poll.
  const pouring = pouringGroups(snapshot);
  const before = useRef(pouring);
  useEffect(() => {
    if (before.current & ~pouring) pollNow.current?.();
    before.current = pouring;
  }, [pouring]);

  useEffect(() => {
    if (!machineId) return;
    const id = machineId;
    const abort = new AbortController();
    const { signal } = abort;
    let timer: ReturnType<typeof setTimeout> | undefined;
    let polling = false;
    let again = false;
    let scanAt = 0;
    let scanDelay = 2000;
    let lastRequest: MachineRequest | undefined;
    let fault = false;
    let loaded = false;
    let sync: ReturnType<typeof shotSync> | undefined;
    let unsubscribe: (() => void) | undefined;

    async function pollLivePages(sync: ReturnType<typeof shotSync>, request: MachineRequest, snapshot?: Snapshot) {
      let delay = 1000;
      let issue = '';
      for (const [index, group] of (snapshot?.groups ?? []).entries()) {
        if (!group.enabled) continue;
        try {
          const button = group.extracting ? buttons.indexOf(group.button) : undefined;
          const result = await sync.livePage(request, index + 1, signal, button);
          if (result.more) delay = 0;
          if (result.refresh) {
            scanAt = 0;
            scanDelay = 2000;
          }
        } catch {
          issue = 'Some live samples could not be read. The app will retry.';
        }
      }
      return { delay, issue };
    }

    // Without an issue, the last one stays.
    function show(sync: ReturnType<typeof shotSync>, live: LiveShot[], issue?: string) {
      if (signal.aborted) return;
      const finished = sync.finished();
      setState((old) => {
        if (old?.machineId !== id) return old;
        const next = issue ?? old.issue;
        if (live.length === 0 && old.live.length === 0 && finished.length === 0 && old.finished.length === 0 && next === old.issue) return old;
        return { ...old, live, finished, issue: next };
      });
    }

    async function pollMachineHistory(sync: ReturnType<typeof shotSync>, request?: MachineRequest, snapshot?: Snapshot) {
      if (!request) return { delay: 1000, issue: '', live: [] };

      const pages = await pollLivePages(sync, request, snapshot);
      let { issue } = pages;
      // The scan below takes several reads. A finished shot doesn't wait for it.
      show(sync, liveShots(sync.windows, snapshot));
      if (Date.now() >= scanAt) {
        try {
          const result = await sync.history(request, signal);
          fault = result.fault;
          // Check for summaries delayed by settlement, then back off when the machine is idle.
          scanAt = Date.now() + scanDelay;
          scanDelay = Math.min(120_000, scanDelay * 2);
        } catch {
          scanAt = Date.now() + 2000;
          issue = 'Could not sync shot history. The app will retry.';
        }
      }
      return { delay: pages.delay, issue, live: liveShots(sync.windows, snapshot) };
    }

    async function poll() {
      polling = true;
      again = false;
      let delay = 1000;
      try {
        const store = await openShotHistory();
        signal.throwIfAborted();
        sync ??= shotSync(id, store);
        watching.current = sync;
        unsubscribe ??= store.subscribe((owner, changes) => {
          if (owner !== id || signal.aborted || !loaded) return;
          setState((old) => old?.machineId === id ? { ...old, stored: applyShotChanges(old.stored, changes) } : old);
        });
        if (!loaded) {
          const stored = await store.load(id);
          signal.throwIfAborted();
          loaded = true;
          setState({ machineId: id, stored, live: [], finished: [], issue: '' });
        }
        const latest = current();
        const { snapshot } = latest;
        const request = latest.machineId === id ? latest.request : undefined;
        if (request !== lastRequest) {
          scanAt = 0;
          scanDelay = 2000;
          lastRequest = request;
        }
        const update = await pollMachineHistory(sync, request, snapshot);
        delay = update.delay;
        show(sync, update.live, fault ? 'The machine could not read all of its saved shots.' : update.issue);
      } catch {
        loaded = false;
        if (!signal.aborted) setState((old) => ({
          machineId: id, stored: old?.machineId === id ? old.stored : [],
          live: [], finished: [], issue: 'Could not load shot history on this phone. The app will retry.',
        }));
      } finally {
        polling = false;
        if (!signal.aborted) timer = setTimeout(() => void poll(), again ? 0 : delay);
      }
    }

    pollNow.current = () => {
      again = true;
      if (polling) return;
      clearTimeout(timer);
      void poll();
    };
    void poll();
    return () => {
      abort.abort();
      pollNow.current = undefined;
      watching.current = undefined;
      unsubscribe?.();
      clearTimeout(timer);
    };
  }, [machineId]);

  const selected = machineId !== undefined && state?.machineId === machineId ? state : undefined;
  const stored = selected?.stored;
  const { shots, missing } = useMemo(() => listShots(stored ?? []), [stored]);
  const readCurve = useCallback(async (key: string) => (
    machineId ? (await openShotHistory()).curve(machineId, key) : undefined
  ), [machineId]);
  const closeFinished = useCallback((key: string) => setClosed((old) => [...old, key]), []);
  const remove = useMemo(() => (
    machineId ? async (id: string) => (await openShotHistory()).remove(machineId, id) : undefined
  ), [machineId]);
  return {
    shots,
    missing,
    readCurve,
    live: request ? selected?.live ?? [] : [],
    finished: (selected?.finished ?? []).map((shot) => ({ ...shot, closed: closed.includes(shot.key) })),
    closeFinished,
    issue: selected?.issue ?? '',
    remove,
  };
}

// The groups that run a shot or flush, one bit each.
function pouringGroups(snapshot?: Snapshot) {
  let bits = 0;
  for (const [i, { extracting, cycle }] of (snapshot?.groups ?? []).entries()) if (extracting && !cycle) bits |= 1 << i;
  return bits;
}

function liveShots(windows: ReturnType<typeof shotSync>['windows'], snapshot?: Snapshot): LiveShot[] {
  return [...windows].flatMap(([group, window]) => {
    const state = snapshot?.groups[group - 1];
    if (!window.active || window.start === undefined || !state?.extracting || state.cycle) return [];
    const last = window.curve.at(-1);
    return [{
      group, start: window.start, button: buttons.indexOf(state.button),
      pulses: last?.pulses ?? state.pulses, target: state.target,
      grams: last?.grams ?? null, curve: window.curve,
    }];
  });
}
