import { MachineCommandRejected, type MachineRequest } from './machine-commands.ts';
import { readLiveSamples, readShotSummaries } from './shot-protocol.ts';
import type { createShotHistory } from './shot-history.ts';
import type { Sample } from './shots.ts';

type Store = Pick<Awaited<ReturnType<typeof createShotHistory>>, 'merge' | 'discardCapture'>;
type Window = { id: bigint; next: bigint; active: boolean; start?: number; curve: Sample[] };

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
    const curve = [...(continuing?.curve ?? []), ...delta].slice(-128);
    const elapsed = curve.at(-1)?.t ?? 0;
    const more = page.next < page.end;
    // A completed or backlogged ring does not say when these samples were taken.
    const start = continuing?.start ??
      (page.active && !more && delta.length ? Date.now() - elapsed : undefined);
    let changed = false;
    const closed = page.id !== 0n && !page.active && (!continuing || continuing.active);
    if (page.id && !page.active && !more && elapsed < 5000 && (closed || delta.length)) {
      await store.discardCapture(machineId, page.namespace, page.id.toString());
    } else if (delta.length) {
      const id = page.id.toString();
      changed = await store.merge(machineId, page.namespace, [{ id, group, button, start, curve: delta }]);
    }
    windows.set(group, {
      id: page.id,
      next: cursor > page.next ? cursor : page.next,
      active: page.active,
      start,
      curve,
    });
    return { changed, refresh: switched || closed || (!continuing && !!previous?.active), more };
  }

  return {
    windows,
    livePage,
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
      const changed = await store.merge(machineId, namespace, records.map(({ unix, ...shot }) => {
        if (unix) return { ...shot, time: unix * 1000 };
        const boot = bootTimes.get(shot.boot);
        return boot === undefined ? { ...shot, time: null }
          : { ...shot, time: boot + shot.uptime * 1000, estimatedTime: true };
      }));
      return { changed, fault };
    },
  };
}
