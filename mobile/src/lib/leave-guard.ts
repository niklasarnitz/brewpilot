export type GuardedPage = Readonly<{
  // Why saving is not possible now.
  blocked?: string;
  changed: boolean;
  discard: () => void;
  save: () => Promise<boolean>; // True once the machine confirmed.
  // A write runs. Leaving waits for it.
  saving: boolean;
}>;

type Question = Readonly<{ blocked?: string; discard: () => void; save?: () => void; stay: () => void }>;

const holdsBack = ({ changed, saving }: GuardedPage) => changed || saving;

// Holds back leaving a page with unsaved input. Pages report their state under an ID.
export function createLeaveGuard(ask: (question: Question) => void) {
  const pages = new Map<string, GuardedPage>();
  const listeners = new Set<() => void>();
  let next: (() => void) | undefined;
  let askedAt = -Infinity;

  const active = () => [...pages.values()].some(holdsBack);

  function update(change: () => void) {
    const before = active();
    change();
    if (active() !== before) for (const listener of listeners) listener();
  }

  // Leaves afterwards if that was asked for meanwhile, but only after a confirmed write.
  async function run(write: () => Promise<boolean>) {
    const done = await write();
    const go = next;
    next = undefined;
    if (done) go?.();
  }

  const save = (id: string) => run(async () => {
    const page = pages.get(id);
    // The machine may have become busy while the question was open.
    if (!page || page.blocked || !await page.save()) return false;
    // Shows what the machine stored, and clears typed passwords.
    pages.get(id)?.discard();
    return true;
  });

  return {
    active,
    subscribe: (listener: () => void) => {
      listeners.add(listener);
      return () => { listeners.delete(listener); };
    },
    show: (id: string, page: GuardedPage) => update(() => pages.set(id, page)),
    remove: (id: string) => update(() => pages.delete(id)),
    save,
    run,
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
      // Quick repeated taps ask once. Not longer, a question asked while the app goes to the background may never show.
      if (Date.now() - askedAt < 1000) return;
      askedAt = Date.now();
      const answered = () => { askedAt = -Infinity; };
      ask({
        blocked,
        stay: answered,
        discard() {
          answered();
          pages.get(id)?.discard();
          go();
        },
        save: blocked ? undefined : () => {
          answered();
          next = go;
          void save(id);
        },
      });
    },
  };
}
