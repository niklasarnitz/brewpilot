export type GuardedPage = Readonly<{
  changed: boolean;
  saving: boolean;
  // Why saving is not possible now.
  blocked?: string;
  save: () => Promise<boolean>; // True once the machine confirmed.
  discard: () => void;
}>;

type Question = Readonly<{ blocked?: string; discard: () => void; save?: () => void }>;

const holdsBack = ({ changed, saving }: GuardedPage) => changed || saving;

// Holds back leaving a page with unsaved input. Pages report their state under an ID.
export function createLeaveGuard(ask: (question: Question) => void) {
  const pages = new Map<string, GuardedPage>();
  const listeners = new Set<() => void>();
  let next: (() => void) | undefined;

  const active = () => [...pages.values()].some(holdsBack);

  function update(change: () => void) {
    const before = active();
    change();
    if (active() !== before) listeners.forEach((listener) => listener());
  }

  async function save(id: string) {
    const page = pages.get(id);
    // The machine may have become busy while the question was open.
    const saved = !!page && !page.blocked && await page.save();
    const go = next;
    next = undefined;
    if (!saved) return;
    // Shows what the machine stored, and clears typed passwords.
    pages.get(id)?.discard();
    go?.();
  }

  return {
    active,
    subscribe(listener: () => void) {
      listeners.add(listener);
      return () => { listeners.delete(listener); };
    },
    show: (id: string, page: GuardedPage) => update(() => pages.set(id, page)),
    remove: (id: string) => update(() => pages.delete(id)),
    save,
    // Runs go now, after a save, or not at all.
    leave(go: () => void) {
      const held = [...pages].find(([, page]) => holdsBack(page));
      if (!held) {
        go();
        return;
      }
      const [id, { saving, blocked }] = held;
      if (saving) {
        next = go;
        return;
      }
      ask({
        blocked,
        discard() {
          pages.get(id)?.discard();
          go();
        },
        save: blocked ? undefined : () => {
          next = go;
          void save(id);
        },
      });
    },
  };
}
