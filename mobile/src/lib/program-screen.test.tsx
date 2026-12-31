import type { ContextType, ReactNode } from 'react';
import { renderToStaticMarkup } from 'react-dom/server';
import { beforeEach, test, vi } from 'vitest';
import ProgramByWeight from '@/app/doses/program';
import type { MachineSettings } from '@/ble/machine-settings';
import { MachineContext, type Session } from '@/context/machine';
import { assert } from '@/test/assert';

// Renders the page without native modules. Its focus effects run by hand, as a tab switch does without unmounting it.
type Children = Readonly<{ children?: ReactNode }>;
type Fake<Module> = Partial<Record<keyof Module, unknown>>;
type Effect = () => (() => void) | undefined;

const page = vi.hoisted(() => ({ effects: [] as Effect[], actions: new Map<string, () => unknown>() }));

function childrenOnly({ children }: Children) {
  return <>{children}</>;
}

vi.mock('react-native', () => ({
  View: childrenOnly, Pressable: childrenOnly, AppState: { currentState: 'background' },
}) satisfies Fake<typeof import('react-native')>);
vi.mock('expo-router', () => ({
  router: {}, Stack: { Screen: () => <></> }, usePreventRemove: () => {},
  useFocusEffect: (effect: Effect) => { page.effects.push(effect); },
}) satisfies Fake<typeof import('expo-router')>);
vi.mock(import('@/components/dose-name'), () => ({ DoseName: () => <></> }));
vi.mock(import('@/components/machine/scale-status'), () => ({ ScaleStatus: () => <></> }));
vi.mock(import('@/components/ui/action'), () => ({
  Action: ({ label, run }) => {
    page.actions.set(label, run);
    return <>{label}</>;
  },
}));
vi.mock(import('@/components/ui/block-hint'), () => ({ BlockHint: () => <></> }));
vi.mock(import('@/components/ui/card'), () => ({ Card: childrenOnly }));
vi.mock(import('@/components/ui/field'), () => ({ NumberField: () => <></> }));
vi.mock(import('@/components/ui/notice'), () => ({ Notice: () => <></> }));
vi.mock(import('@/components/ui/progress-bar'), () => ({ ProgressBar: () => <></> }));
vi.mock(import('@/components/ui/settings-scroll'), () => ({ SettingsScroll: childrenOnly }));
vi.mock(import('@/components/ui/text'), () => ({ Text: childrenOnly }));
vi.mock(import('@/context/machine'), async (original) => ({ ...await original(), supportsCommands: () => true }));
vi.mock(import('@/lib/activities'), () => ({ armBlock: () => undefined }));
const settingsRead = vi.hoisted(() => ({ next: undefined as Promise<MachineSettings> | undefined }));
vi.mock(import('@/ble/machine-settings'), async (original) => {
  const actual = await original();
  return {
    ...actual,
    machineCommands: (request) => ({
      ...actual.machineCommands(request),
      settings: async () => settingsRead.next ?? Promise.reject(new Error('No settings')),
    }),
  };
});

const loaded = { mode: 0, doseState: 'loaded' } as Partial<MachineSettings> as MachineSettings;
const calls: unknown[][] = [];

// Returns how the page is left.
function open() {
  const balance: Partial<NonNullable<Session['balance']>> = {
    link: 3, mode: 0, programState: 'idle', programOwner: 0, phase: 'idle', grams: 0, monitorLost: false, groups: [],
    program: async (...args) => { calls.push(args); },
    end: async (owner) => { calls.push(['end', owner]); },
  };
  const session: Partial<ContextType<typeof MachineContext>> = {
    machineId: '0001ABCDEF23', connected: true, balance: balance as Session['balance'],
    check: { faults: {}, additions: 0, recheck: () => {} }, request: async () => new Uint8Array(),
  };
  renderToStaticMarkup(<MachineContext value={session as ContextType<typeof MachineContext>}><ProgramByWeight /></MachineContext>);
  const leave = page.effects.map((effect) => effect());
  return () => { for (const end of leave) end?.(); };
}

const settle = () => new Promise((resolve) => { setTimeout(resolve); });
const press = () => {
  const run = page.actions.get('Arm for 36.0 g');
  assert.isDefined(run);
  run();
};
const sent = () => calls.filter(([command]) => command !== 'open' && command !== 'close');

beforeEach(() => {
  calls.length = 0;
  page.effects.length = 0;
  page.actions.clear();
  settingsRead.next = Promise.resolve(loaded);
});

test('switching to another tab disarms what the page armed, by its own number', async () => {
  const leave = open();
  press();
  await settle();
  const owner = sent()[0]?.[2];
  assert.ok(typeof owner === 'number' && owner > 0);
  assert.deepStrictEqual(sent(), [['arm', 360, owner]]);
  leave();
  assert.deepStrictEqual(sent(), [['arm', 360, owner], ['end', owner]]);
});

test('switching to another tab before the settings are read keeps the page from arming', async () => {
  const reading = Promise.withResolvers<MachineSettings>();
  settingsRead.next = reading.promise;
  const leave = open();
  press();
  leave();
  // Back on the page, the old request still must not arm.
  for (const effect of page.effects) effect();
  reading.resolve(loaded);
  await settle();
  assert.deepStrictEqual(sent(), []);
});

test('leaving without having armed sends nothing', () => {
  open()();
  assert.deepStrictEqual(sent(), []);
});
