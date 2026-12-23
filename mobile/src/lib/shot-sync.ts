import { MachineCommandRejected, type MachineRequest } from './machine-commands.ts';
import { readLiveSamples, readShotSummaries } from './shot-protocol.ts';
import { storedId, type createShotHistory } from './shot-history.ts';
import { weightsOf, type FinishedShot, type Sample } from './shots.ts';

type Store = Pick<Awaited<ReturnType<typeof createShotHistory>>, 'merge' | 'discardCapture'>;
type Window = {
  id: bigint; key: string; next: bigint; active: boolean; button?: number; start?: number; curve: Sample[];
  // Scale readings after the valve closed, and how many of them the store has.
  settling: { t: number; grams: number }[]; saved: number;
};
type Observation = { phase: string; grams: number | null };

const minimumMs = 5000; // Shorter extractions are flushes, not shots.

// The machine stops sampling when the valve closes. Number the readings after it from there.
function settlingSamples({ next, curve, settling }: Window): Sample[] {
  const last = curve.at(-1);
  if (!last) return [];
  return settling.filter(({ t }) => t > last.t).map(({ t, grams }, i) => (
    { t, grams, pulses: last.pulses, index: (next + BigInt(i)).toString(), settling: true }
  ));
}

// One instance per selected hardware ID. Each pull uses the current transport.
export function shotSync(machineId: string, store: Store) {
  const windows = new Map<number, Window>();
  let namespace: bigint | undefined;

  function selectNamespace(next: bigint) {
    if (namespace === next) return false;
    namespace = next;
    windows.clear();
    return true;
  }

  async function livePage(request: MachineRequest, group: number, signal: AbortSignal, button?: number) {
    signal.throwIfAborted();
    const previous = windows.get(group);
    let rediscovered = false;
    let page = await readLiveSamples(request, group, previous?.id ?? 0n, previous?.next ?? 0n, namespace)
      .catch((error: unknown) => {
        signal.throwIfAborted();
        // Reused IDs can get Invalid rather than Stale if the old index is beyond the new ring.
        if (!previous?.id || !(error instanceof MachineCommandRejected) || (error.result !== 4 && error.result !== 3)) throw error;
        rediscovered = true;
        return readLiveSamples(request, group, 0n, 0n);
      });
    signal.throwIfAborted();
    const switched = selectNamespace(page.namespace);
    if (switched && previous?.id && !rediscovered) {
      // The reply can satisfy the old cursor even when a full erase reused its ID and indices.
      page = await readLiveSamples(request, group, 0n, 0n);
      signal.throwIfAborted();
      selectNamespace(page.namespace);
    }
    const continuing = !switched && previous?.id === page.id ? previous : undefined;
    const cursor = continuing?.next ?? 0n;
    const repeated = cursor > page.first ? cursor - page.first : 0n;
    const delta = page.samples.slice(Number(repeated));
    const curve = [...(continuing?.curve ?? []), ...delta];
    const elapsed = curve.at(-1)?.t ?? 0;
    const more = page.next < page.end;
    // A completed or backlogged ring does not say when these samples were taken.
    const start = continuing?.start ??
      (page.active && !more && delta.length ? Date.now() - elapsed : undefined);
    const closed = page.id !== 0n && !page.active && (!continuing || continuing.active);
    if (page.id && !page.active && !more && elapsed < minimumMs && (closed || delta.length)) {
      await store.discardCapture(machineId, page.namespace, page.id.toString());
    } else if (delta.length) {
      const id = page.id.toString();
      await store.merge(machineId, page.namespace, [{ id, group, button, start, curve: delta }]);
    }
    const window: Window = {
      id: page.id,
      key: storedId(page.namespace, page.id.toString()),
      next: cursor > page.next ? cursor : page.next,
      active: page.active,
      button: button ?? continuing?.button,
      start,
      curve,
      settling: continuing?.settling ?? [],
      saved: continuing?.saved ?? 0,
    };
    windows.set(group, window);
    if (continuing && !continuing.active && !more && elapsed >= minimumMs) {
      const settling = settlingSamples(window);
      if (settling.length > window.saved) {
        await store.merge(machineId, page.namespace, [{ id: page.id.toString(), curve: settling.slice(window.saved) }]);
        window.saved = settling.length;
      }
    }
    return { refresh: switched || closed || (!continuing && !!previous?.active), more };
  }

  return {
    windows,
    livePage,
    // Continue a curve with the scale's readings until the weight settles.
    settle(groups: readonly Observation[], now: number) {
      groups.forEach(({ phase, grams }, i) => {
        const window = windows.get(i + 1);
        if (phase === 'settling' && grams !== null && window?.start !== undefined)
          window.settling.push({ t: now - window.start, grams });
      });
    },
    // A shot this app watched, until the next one replaces its window.
    finished(): FinishedShot[] {
      return Array.from(windows).flatMap(([group, window]) => {
        const last = window.curve.at(-1);
        if (window.active || window.start === undefined || !last || last.t < minimumMs || !weightsOf(window.curve).length) return [];
        return [{
          key: window.key, group, button: window.button ?? -1, seconds: last.t / 1000,
          curve: [...window.curve, ...settlingSamples(window)],
        }];
      });
    },
    async history(request: MachineRequest, signal: AbortSignal) {
      const { namespace, records, fault } = await readShotSummaries(request, signal);
      signal.throwIfAborted();
      selectNamespace(namespace);
      const bootTimes = new Map<number, number>();
      for (const record of records) {
        if (record.unix) bootTimes.set(record.boot, (record.unix - record.uptime) * 1000);
      }
      for (const record of records) {
        const window = windows.get(record.group);
        if (!bootTimes.has(record.boot) && window?.start !== undefined && window.id.toString() === record.id) {
          bootTimes.set(record.boot, window.start + record.duration * 100 - record.uptime * 1000);
        }
      }
      await store.merge(machineId, namespace, records.map(({ unix, ...shot }) => {
        if (unix) return { ...shot, time: unix * 1000 };
        const boot = bootTimes.get(shot.boot);
        return boot === undefined ? { ...shot, time: null }
          : { ...shot, time: boot + shot.uptime * 1000, estimatedTime: true };
      }));
      return { fault };
    },
  };
}
