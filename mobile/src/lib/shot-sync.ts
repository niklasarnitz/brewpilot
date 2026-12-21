import { MachineCommandRejected, type MachineRequest } from './machine-commands.ts';
import { readLiveSamples, readShotSummaries } from './shot-protocol.ts';
import type { createShotHistory } from './shot-history.ts';
import type { Sample } from './shots.ts';

type Store = Pick<Awaited<ReturnType<typeof createShotHistory>>, 'merge' | 'discardCapture'>;
type Window = { id: bigint; next: bigint; active: boolean; start: number; curve: Sample[] };

// One instance per selected hardware ID. Each pull uses the current transport.
export function shotSync(machineId: string, store: Store) {
  const windows = new Map<number, Window>();

  async function livePage(request: MachineRequest, group: number, signal: AbortSignal) {
    signal.throwIfAborted();
    const previous = windows.get(group);
    const page = await readLiveSamples(request, group, previous?.id ?? 0n, previous?.next ?? 0n)
      .catch((error: unknown) => {
        signal.throwIfAborted();
        if (!previous?.id || !(error instanceof MachineCommandRejected) || error.result !== 4) throw error;
        // Only a machine-confirmed stale cursor means this group needs rediscovery.
        return readLiveSamples(request, group, 0n, 0n);
      });
    signal.throwIfAborted();
    const same = previous?.id === page.id;
    const repeated = same && previous.next > page.first ? previous.next - page.first : 0n;
    const delta = page.samples.slice(Number(repeated));
    const curve = [...(same ? previous.curve : []), ...delta].slice(-128);
    const elapsed = curve.at(-1)?.t ?? 0;
    const estimatedStart = Date.now() - elapsed;
    const more = page.next < page.end;
    let changed = false;
    if (delta.length) {
      const id = page.id.toString();
      if (!page.active && !more && elapsed < 5000) await store.discardCapture(machineId, id);
      else changed = await store.merge(machineId, [{ id, curve: delta }]);
    }
    windows.set(group, {
      id: page.id,
      next: same && previous.next > page.next ? previous.next : page.next,
      active: page.active,
      start: same ? Math.min(previous.start, estimatedStart) : estimatedStart,
      curve,
    });
    return { changed, closed: page.id !== 0n && !page.active && (!same || previous.active), more };
  }

  return {
    windows,
    livePage,
    async history(request: MachineRequest, signal: AbortSignal) {
      const { records, fault } = await readShotSummaries(request, signal);
      signal.throwIfAborted();
      const changed = await store.merge(machineId, records.map(({ unix, ...shot }) => ({
        ...shot, time: unix ? unix * 1000 : null,
      })));
      return { changed, fault };
    },
  };
}
