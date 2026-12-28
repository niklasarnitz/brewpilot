import { type DiagnosticEvent, type MachineCommands, readEvents } from '@/ble/machine-settings';
import { newEvents } from '@/lib/diagnostic-events';
import { type ActiveFaults, lastingCodes } from '@/lib/faults';

export type CheckedState = {
  faults: ActiveFaults;
  counters?: Awaited<ReturnType<MachineCommands['counters']>>;
  assignments?: Awaited<ReturnType<MachineCommands['scaleAssignments']>>;
};

const checkMs = 8000;

// Repeats reading what the status does not carry, one run at a time: new diagnostic events, lasting faults, the
// name, the shots since cleaning and, with two groups, the scales. Failed reads change nothing.
export function machineCheck({ commands, twoGroups, previous, awake, onEvents, onName, onState }: {
  commands: Pick<MachineCommands, 'event' | 'total' | 'machineName' | 'counters' | 'scaleAssignments'>;
  twoGroups: boolean;
  previous?: readonly DiagnosticEvent[]; // From before a reconnect.
  awake: () => boolean;
  onEvents: (events: DiagnosticEvent[], added: DiagnosticEvent[]) => void;
  onName: (name: string) => void;
  onState: (part: Partial<CheckedState>) => void;
}) {
  const codes = new Set<number>();
  const faults: Record<number, number> = {};
  let known = previous;
  let asked = true;
  let running = false;
  let stopped = false;
  let timer: ReturnType<typeof setTimeout> | undefined;

  // The first events are the baseline, so they are read before anything else.
  async function checkEvents() {
    const events = await readEvents(commands).catch(() => undefined);
    if (stopped || !events) return;
    const added = known ? newEvents(known, events) : [];
    known = events;
    // A fault that begins always leaves an event.
    for (const { code } of added) if (lastingCodes.includes(code)) codes.add(code);
    onEvents(events, added);
  }

  async function checkFaults() {
    for (const code of [...codes]) {
      const total = await commands.total(code).catch(() => undefined);
      if (stopped) return;
      if (!total) continue;
      faults[code] = total.active;
      if (!total.active) codes.delete(code);
    }
    onState({ faults: { ...faults } });
  }

  async function checkState() {
    const name = await commands.machineName().catch(() => undefined);
    if (stopped) return;
    if (name) onName(name);
    const counters = await commands.counters().catch(() => undefined);
    if (stopped) return;
    if (counters) onState({ counters });
    if (!twoGroups) return;
    const assignments = await commands.scaleAssignments().catch(() => undefined);
    if (!stopped && assignments) onState({ assignments });
  }

  async function run() {
    running = true;
    if (asked) for (const code of lastingCodes) codes.add(code);
    asked = false;
    if (awake()) {
      await checkEvents();
      if (!stopped) await checkState();
      if (!stopped) await checkFaults();
    }
    running = false;
    if (stopped) return;
    if (asked) void run();
    else timer = setTimeout(() => void run(), checkMs);
  }

  void run();
  return {
    // Reads everything now, or right after the current run.
    recheck() {
      if (stopped) return;
      asked = true;
      if (running) return;
      clearTimeout(timer);
      void run();
    },
    stop() {
      stopped = true;
      clearTimeout(timer);
    },
  };
}
