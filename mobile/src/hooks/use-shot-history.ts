import { useEffect, useEffectEvent, useState } from 'react';
import { buttons, type Snapshot } from '@/ble/protocol';
import type { LiveShot } from '@/lib/shot-recorder';
import type { Shot } from '@/lib/shots';
import { openShotHistory } from '@/lib/shot-store';
import type { MachineRequest } from '@/lib/machine-commands';
import { shotSync } from '@/lib/shot-sync';

type State = { machineId: string; shots: Shot[]; live: LiveShot[]; issue: string };

// The selected hardware ID outlives a command link or a pause for OTA.
export function useShotHistory(machineId?: string, request?: MachineRequest, snapshot?: Snapshot) {
  const [state, setState] = useState<State>();
  const current = useEffectEvent(() => ({ machineId, request, snapshot }));

  useEffect(() => {
    if (!machineId) return;
    const id = machineId;
    const abort = new AbortController();
    const { signal } = abort;
    let timer: ReturnType<typeof setTimeout> | undefined;
    let scanAt = 0;
    let scanDelay = 2000;
    let lastRequest: MachineRequest | undefined;
    let fault = false;
    let loaded = false;
    let sync: ReturnType<typeof shotSync> | undefined;

    async function pollLivePages(sync: ReturnType<typeof shotSync>, request: MachineRequest, snapshot?: Snapshot) {
      let delay = 1000;
      let issue = '';
      let changed = false;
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
          changed ||= result.changed;
        } catch {
          issue = 'Some live samples could not be read. The app will retry.';
        }
      }
      return { delay, issue, changed };
    }

    async function pollMachineHistory(sync: ReturnType<typeof shotSync>, request?: MachineRequest, snapshot?: Snapshot) {
      if (!request) return { delay: 1000, issue: '', changed: false, live: [] };

      let { delay, issue, changed } = await pollLivePages(sync, request, snapshot);
      if (Date.now() >= scanAt) {
        try {
          const result = await sync.history(request, signal);
          fault = result.fault;
          changed ||= result.changed;
          // Check for summaries delayed by settlement, then back off when the machine is idle.
          scanAt = Date.now() + scanDelay;
          scanDelay = Math.min(120_000, scanDelay * 2);
        } catch {
          scanAt = Date.now() + 2000;
          issue = 'Could not sync shot history. The app will retry.';
        }
      }
      return { delay, issue, changed, live: liveShots(sync.windows, snapshot) };
    }

    async function poll() {
      let delay = 1000;
      try {
        const store = await openShotHistory();
        signal.throwIfAborted();
        sync ??= shotSync(id, store);
        if (!loaded) {
          const shots = await store.load(id);
          signal.throwIfAborted();
          loaded = true;
          setState({ machineId: id, shots, live: [], issue: '' });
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
        const { changed, live } = update;
        const shots = changed ? await store.load(id) : undefined;
        if (!signal.aborted) {
          const issue = fault ? 'The machine could not read all of its saved shots.' : update.issue;
          setState((old) => {
            if (old?.machineId !== id) return { machineId: id, shots: shots ?? [], live, issue };
            if (!shots && !live.length && !old.live.length && issue === old.issue) return old;
            return { ...old, shots: shots ?? old.shots, live, issue };
          });
        }
      } catch {
        loaded = false;
        if (!signal.aborted) setState((old) => ({
          machineId: id, shots: old?.machineId === id ? old.shots : [],
          live: [], issue: 'Could not load shot history on this phone. The app will retry.',
        }));
      } finally {
        if (!signal.aborted) timer = setTimeout(() => void poll(), delay);
      }
    }

    void poll();
    return () => {
      abort.abort();
      clearTimeout(timer);
    };
  }, [machineId]);

  const selected = machineId !== undefined && state?.machineId === machineId ? state : undefined;
  return {
    shots: selected?.shots ?? [],
    live: request ? selected?.live ?? [] : [],
    issue: selected?.issue ?? '',
    remove: machineId ? async (id: string) => {
      await (await openShotHistory()).remove(machineId, id);
      setState((old) => old?.machineId === machineId
        ? { ...old, shots: old.shots.filter((shot) => shot.key !== id) } : old);
    } : undefined,
  };
}

function liveShots(windows: ReturnType<typeof shotSync>['windows'], snapshot?: Snapshot): LiveShot[] {
  return Array.from(windows).flatMap(([group, window]) => {
    const state = snapshot?.groups[group - 1];
    if (!window.active || window.start === undefined || !state?.extracting || state.cycle) return [];
    const last = window.curve.at(-1);
    return [{
      group, start: window.start, button: buttons.indexOf(state.button),
      programming: snapshot?.programming !== 'Off',
      pulses: last?.pulses ?? state.pulses, target: state.target,
      grams: last?.grams ?? null, curve: window.curve,
    }];
  });
}
