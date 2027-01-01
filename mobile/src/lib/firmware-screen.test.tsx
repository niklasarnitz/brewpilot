import type { ContextType, ReactNode } from 'react';
import { renderToStaticMarkup } from 'react-dom/server';
import { test, vi } from 'vitest';
import FirmwareSettings from '@/app/settings/firmware';
import type { ConnectedBoard } from '@/ble/machine-connection';
import { decode } from '@/ble/protocol';
import { Connect } from '@/components/connect';
import { Banner } from '@/components/machine/banner';
import { Disconnect } from '@/components/machine/disconnect';
import { MachineCard } from '@/components/machine/machine-card';
import { OutdatedFirmware } from '@/components/outdated-firmware';
import { MachineContext, type Session } from '@/context/machine';
import { assert } from '@/test/assert';

// Render the actual components without loading native navigation, BLE or Skia in Node.
type Children = Readonly<{ children?: ReactNode }>;
// The fakes of native modules are simpler than the originals, so only their names are checked.
type Fake<Module> = Partial<Record<keyof Module, unknown>>;

const actions = new Map<string, () => unknown>();
let settingsOpened = 0;
const pushed: string[] = [];

function childrenOnly({ children }: Children) {
  return <>{children}</>;
}

function button(label: string, run: () => unknown, children: ReactNode) {
  actions.set(label, run);
  return <button aria-label={label}>{children}</button>;
}

function press(label: string) {
  const run = actions.get(label);
  assert.isDefined(run, label);
  return run();
}

vi.mock('react-native', () => ({
  View: childrenOnly,
  ScrollView: childrenOnly,
  Pressable: ({ accessibilityLabel, onPress, children }: Children & Readonly<{ accessibilityLabel?: string; onPress: () => void }>) =>
    button(accessibilityLabel ?? renderToStaticMarkup(children).replaceAll(/<[^>]*>/g, ''), onPress, children),
  Linking: { openSettings: () => { settingsOpened++; } },
}) satisfies Fake<typeof import('react-native')>);
vi.mock('react-native-reanimated', () => {
  const entering = { delay: () => entering, duration: () => entering };
  return { default: { View: childrenOnly }, useReducedMotion: () => false, FadeIn: entering, ZoomIn: entering } satisfies Fake<typeof import('react-native-reanimated')>;
});
vi.mock('expo-router', () => ({
  router: { push: (href: string) => pushed.push(href) },
  Stack: { Screen: ({ options }: Readonly<{ options: { gestureEnabled: boolean; headerShown: boolean } }>) =>
    <div data-gesture={String(options.gestureEnabled)} data-header={String(options.headerShown)} /> },
}) satisfies Fake<typeof import('expo-router')>);
vi.mock(import('@/components/steam'), () => ({ Steam: () => <></> }));
vi.mock(import('@/components/ui/action'), () => ({ Action: ({ label, run }) => button(label, run, label) }));
vi.mock(import('@/components/ui/card'), () => ({ Card: ({ children }) => <section>{children}</section> }));
vi.mock(import('@/components/ui/image'), () => ({}));
vi.mock(import('@/components/ui/settings-scroll'), () => ({ SettingsScroll: childrenOnly }));
vi.mock(import('@/components/ui/text'), () => ({ Text: childrenOnly }));
vi.mock(import('@/components/update-progress'), () => ({ Installation: ({ progress, version }) => <>{`${version}: ${progress.phase}`}</> }));
vi.mock(import('@/lib/app-build'), () => ({ appBuild: 'test' }));

type Shared = NonNullable<ContextType<typeof MachineContext>>;
type Release = NonNullable<Shared['firmware']['release']>;

const nothing = () => {};
const snapshot = decode(Uint8Array.of(2, 0x20, 7, 7, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 42, 0, 0, 0));
const board: ConnectedBoard = { protocol: 7, machine: 'rancilio-s27', pcb: '1.0', firmware: 'v0.2.8', name: 'Kitchen' };
const release = (version: string): Release => ({ version, notes: 'Notes', digest: '', size: 0, url: '', signatureUrl: '' });

const sessionWith = (part: Partial<Session>): Session => ({
  saved: undefined, remembered: [], restored: true, nearby: [], machineId: undefined, connection: undefined,
  connected: false, reconnecting: false, offline: '', retry: nothing, snapshot: undefined, board: undefined, updating: undefined,
  hasLogs: false, lines: [], mqtt: undefined, settings: undefined, settingsFresh: false, balance: undefined,
  shots: [], missingShots: new Map(), historyIssue: '', pulls: [], washPhases: [], live: [], finishedShots: [],
  notice: '', installNotice: '',
  readShotCurve: async () => undefined, removeShot: undefined, closeFinishedShot: nothing, nameRead: nothing,
  dismissNotice: nothing, dismissInstallNotice: nothing, setRequest: nothing, clear: nothing,
  request: async () => new Uint8Array(),
  ...part,
});
const firmwareWith = (release?: Release): Shared['firmware'] =>
  ({ release, checking: false, error: '', setError: nothing, check: nothing });

const renderIn = (session: Session, screen: ReactNode, release?: Release) => renderToStaticMarkup(
  <MachineContext value={{ ...session, check: { faults: {}, additions: 0, recheck: nothing }, firmware: firmwareWith(release) }}>
    {screen}
  </MachineContext>,
);
const render = (updating?: Session['updating'], release?: Release) =>
  renderIn(sessionWith({ snapshot, updating }), <FirmwareSettings />, release);

test('the firmware route retains the install version after the BLE release check disappears', () => {
  const updating = { phase: 'installed', version: 'v1.2.3' } as const;
  assert.match(render(updating, release('v1.2.3')), /v1\.2\.3: installed/);
  assert.match(render(updating), /v1\.2\.3: installed/);
  assert.match(render(updating, release('v9.8.7')), /v1\.2\.3: installed/);
  assert.notMatch(render(), /installed/i);
});

test('the firmware route explicitly restores the header and swipe-back after progress', () => {
  assert.match(render({ phase: 'installed', version: 'v1.2.3' }), /data-gesture="false" data-header="false"/);
  assert.match(render(), /data-gesture="true" data-header="true"/);
});

const installNotice = 'Could not confirm that v1.2.3 booted.';

test('the firmware result coexists with stale-state warnings and later log errors', () => {
  const value = sessionWith({
    installNotice, reconnecting: true,
    dismissNotice: () => { value.notice = ''; },
    dismissInstallNotice: () => { value.installNotice = ''; },
  });
  const banner = () => renderIn(value, <Banner />);
  const reconnecting = banner();
  assert.match(reconnecting, /Reconnecting.*Showing the last known state/);
  assert.ok(reconnecting.includes(installNotice));

  value.reconnecting = false;
  value.notice = 'Log stream stopped. Reconnect to resume logging.';
  const connected = banner();
  assert.match(connected, /Log stream stopped/);
  assert.ok(connected.includes(installNotice));
  press('Dismiss firmware update result');
  const remaining = banner();
  assert.match(remaining, /Log stream stopped/);
  assert.ok(!remaining.includes(installNotice));
});

test('the banner offers a retry once the app stopped reconnecting', () => {
  const retry = vi.fn<Session['retry']>();
  const offline = 'Could not find the machine over Bluetooth.';
  const banner = renderIn(sessionWith({ reconnecting: true, offline, retry }), <Banner />);
  assert.match(banner, /Could not find the machine over Bluetooth\. Showing the last known state\..*Retry/);
  assert.notMatch(banner, /Reconnecting/);
  press('Retry');
  assert.strictEqual(retry.mock.calls.length, 1);
});

test('Connect keeps the permission notice and Open settings alongside the firmware result', () => {
  const value = sessionWith({
    installNotice, notice: 'Allow Bluetooth access in Settings, then try again.',
    dismissNotice: () => { value.notice = ''; },
    dismissInstallNotice: () => { value.installNotice = ''; },
  });
  const connect = () => renderToStaticMarkup(<Connect {...value} />);
  const both = connect();
  assert.match(both, /Allow Bluetooth access in Settings/);
  assert.match(both, /Open settings/);
  assert.ok(both.includes(installNotice));
  press('Open settings');
  assert.strictEqual(settingsOpened, 1);
  press('Dismiss connection message');
  const remaining = connect();
  assert.notMatch(remaining, /Allow Bluetooth access|Open settings/);
  assert.ok(remaining.includes(installNotice));
});

test('outdated firmware offers the Bluetooth update and shows its result and progress', async () => {
  const installs: Release[] = [];
  const update = release('v0.2.2');
  const session = sessionWith({
    board: { ...board, name: 'BrewPilot', firmware: 'v0.1.5', pcb: '0.3', updateOnly: true, install: async (item) => { installs.push(item); } },
    installNotice, saved: { id: '0001ABCDEF23', name: 'Kitchen' },
  });
  const outdated = () => renderToStaticMarkup(<OutdatedFirmware firmware={firmwareWith(update)} session={session} />);
  const offer = outdated();
  assert.match(offer, /Kitchen.*PCB 0\.3.*Machine ID · 0001ABCDEF23.*Firmware v0\.1\.5 · App test/);
  assert.ok(offer.includes(installNotice));
  await press('Install v0.2.2 over Bluetooth');
  assert.deepStrictEqual(installs, [update]);
  session.updating = { phase: 'download', version: 'v0.2.2' };
  assert.strictEqual(outdated(), 'v0.2.2: download');
});

test('the machine card names the model only once and opens the name page', () => {
  const card = (name: string, onlyUpdate?: boolean) => renderToStaticMarkup(
    <MachineCard onlyUpdate={onlyUpdate} session={sessionWith({ saved: { id: '0001ABCDEF23', name }, snapshot, board })} />,
  );
  assert.match(card('Kitchen'), /Kitchen.*Rancilio S27 · PCB 1\.0/);
  assert.strictEqual(card('BrewPilot-S27-0001ABCDEF23').match(/Rancilio S27/g)?.length, 1);
  assert.notMatch(card('Kitchen', true), /Rename/);
  card('Kitchen');
  press('Rename');
  assert.deepStrictEqual(pushed, ['/settings/name']);
});

const machines = [{ id: '0001ABCDEF23', name: 'Kitchen' }, { id: '0001ABCDEF24', name: 'Bar' }];

const show = (part: Partial<Session>) => renderToStaticMarkup(<Connect {...sessionWith(part)} />);

test('the start screen lists machines by name, with IDs only for equal names', () => {
  const idle = { saved: machines[0], remembered: machines };
  assert.match(show(idle), /Kitchen.*Reconnect.*Search for other machines.*Bar/);
  assert.notMatch(show(idle), /0001ABC/);
  const twins = [machines[0], { ...machines[1], name: 'Kitchen' }];
  assert.match(show({ saved: twins[0], remembered: twins }), /0001ABCDEF23.*0001ABCDEF24/);
  assert.match(show({ connection: { scan: true }, nearby: twins }), /machine 0001ABCDEF23.*0001ABCDEF24/);
  assert.notMatch(show({ connection: { scan: true }, nearby: machines }), /0001ABC/);
  // One twin is out of range, or the app already connects to one.
  const near = show({ connection: { scan: true }, nearby: twins.slice(0, 1), remembered: twins });
  assert.match(near, /machine 0001ABCDEF23/);
  assert.notMatch(near, /0001ABCDEF24/);
  assert.match(show({ connection: twins[1], remembered: twins }), /0001ABCDEF24/);
  assert.match(show({ connection: { scan: true } }), /Searching….*Stop search/);
  assert.match(show({}), /Search for machines/);
});

test('Disconnect never asks', () => {
  const setRequest = vi.fn<Session['setRequest']>();
  renderToStaticMarkup(<Disconnect setRequest={setRequest} />);
  press('Disconnect');
  assert.deepStrictEqual(setRequest.mock.calls, [[]]);
});
