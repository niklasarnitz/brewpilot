import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import test from 'node:test';
import React from 'react';
import * as jsxRuntime from 'react/jsx-runtime';
import { renderToStaticMarkup } from 'react-dom/server';
import ts from 'typescript';
import * as protocol from '@/ble/protocol';
import * as identity from '@/lib/machine-identity';

// Render the actual components without loading native navigation, BLE or Skia in Node.
const context = React.createContext(null);
const childrenOnly = ({ children }) => children;
const actions = new Map();
let settingsOpened = 0;
const pushed = [];
function button(label, run, children) {
  actions.set(label, run);
  return jsxRuntime.jsx('button', { 'aria-label': label, children });
}

function requireNative(name) {
  switch (name) {
    case 'react': return React;
    case 'react/jsx-runtime': return jsxRuntime;
    case 'react-native': return {
      View: childrenOnly, ScrollView: childrenOnly,
      Pressable: ({ accessibilityLabel, onPress, children }) => button(accessibilityLabel ?? renderToStaticMarkup(children).replace(/<[^>]*>/g, ''), onPress, children),
      Linking: { openSettings: () => { settingsOpened++; } },
    };
    case 'react-native-reanimated': {
      const entering = { delay: () => entering, duration: () => entering };
      return { __esModule: true, default: { View: childrenOnly }, useReducedMotion: () => false, FadeIn: entering, ZoomIn: entering };
    }
    case 'expo-router': return { router: { push: (href) => pushed.push(href) }, Stack: { Screen: ({ options }) => jsxRuntime.jsx('div', {
      'data-header': String(options.headerShown), 'data-gesture': String(options.gestureEnabled),
    }) } };
    case '@/context/machine': return { MachineContext: context };
    case '@/ble/protocol': return protocol;
    case '@/components/steam': return { Steam: () => null };
    case '@/components/machine/machine-card': return machineCard;
    case '@/components/machine/disconnect': return disconnect;
    case '@/hooks/use-leave-guard': return { leaveGuard: { leave: (run) => run() } };
    case '@/lib/machine-identity': return identity;
    case '@/components/ui/card': return { Card: 'section' };
    case '@/components/ui/close-button': return closeButton;
    case '@/components/ui/image': return { Image: () => null };
    case '@/components/ui/notice': return { Notice };
    case '@/components/ui/settings-scroll': return { SettingsScroll: childrenOnly };
    case '@/components/ui/text': return { Text: childrenOnly };
    case '@/components/machine/bluetooth-firmware': return bluetoothFirmware;
    case '@/components/ui/action': return { Action: ({ label, run }) => button(label, run, label) };
    case '@/components/update-progress': return { Installation: ({ progress, version }) => `${version}: ${progress.phase}` };
    case '@/lib/activities': return { isBusy: () => false, isProgramActive: () => false, writeBlock: () => undefined };
    case '@/lib/app-build': return { appBuild: 'test' };
    default: throw new Error(`Unexpected module: ${name}`);
  }
}

function loadComponent(path) {
  const source = readFileSync(new URL(path, import.meta.url), 'utf8');
  const { outputText } = ts.transpileModule(source, { compilerOptions: {
    jsx: ts.JsxEmit.ReactJSX, module: ts.ModuleKind.CommonJS,
  } });
  const exports = {};
  new Function('require', 'exports', outputText)(requireNative, exports);
  return exports;
}

const closeButton = loadComponent('../components/ui/close-button.tsx');
const { Notice } = loadComponent('../components/ui/notice.tsx');
const machineCard = loadComponent('../components/machine/machine-card.tsx');
const disconnect = loadComponent('../components/machine/disconnect.tsx');
const bluetoothFirmware = loadComponent('../components/machine/bluetooth-firmware.tsx');
const firmware = loadComponent('../app/settings/firmware.tsx').default;
const { Banner } = loadComponent('../components/machine/banner.tsx');
const { Connect } = loadComponent('../components/connect.tsx');
const { OutdatedFirmware } = loadComponent('../components/outdated-firmware.tsx');

function render(updating, release) {
  return renderToStaticMarkup(React.createElement(context, { value: {
    snapshot: { uptime: 42 }, updating, firmware: { release },
  } }, React.createElement(firmware)));
}

test('the firmware route retains the install version after the BLE release check disappears', () => {
  const updating = { phase: 'installed', version: 'v1.2.3' };
  assert.match(render(updating, { version: 'v1.2.3' }), /v1\.2\.3: installed/);
  assert.match(render(updating), /v1\.2\.3: installed/);
  assert.match(render(updating, { version: 'v9.8.7' }), /v1\.2\.3: installed/);
  assert.doesNotMatch(render(undefined), /installed/i);
});

test('the firmware route explicitly restores the header and swipe-back after progress', () => {
  assert.match(render({ phase: 'installed', version: 'v1.2.3' }), /data-header="false" data-gesture="false"/);
  assert.match(render(undefined), /data-header="true" data-gesture="true"/);
});

const installNotice = 'Could not confirm that v1.2.3 booted.';

test('the firmware result coexists with stale-state warnings and later log errors', () => {
  const value = {
    installNotice, notice: '', reconnecting: true,
    dismissNotice: () => { value.notice = ''; },
    dismissInstallNotice: () => { value.installNotice = ''; },
  };
  const banner = () => renderToStaticMarkup(React.createElement(context, { value }, React.createElement(Banner)));
  const reconnecting = banner();
  assert.match(reconnecting, /Reconnecting.*Showing the last known state/);
  assert.ok(reconnecting.includes(installNotice));

  value.reconnecting = false;
  value.notice = 'Log stream stopped. Reconnect to resume logging.';
  const connected = banner();
  assert.match(connected, /Log stream stopped/);
  assert.ok(connected.includes(installNotice));
  actions.get('Dismiss firmware update result')();
  const remaining = banner();
  assert.match(remaining, /Log stream stopped/);
  assert.ok(!remaining.includes(installNotice));
});

test('Connect keeps the permission notice and Open settings alongside the firmware result', () => {
  const value = {
    installNotice, notice: 'Allow Bluetooth access in Settings, then try again.', restored: true,
    nearby: [], remembered: [],
    dismissNotice: () => { value.notice = ''; },
    dismissInstallNotice: () => { value.installNotice = ''; },
  };
  const connect = () => renderToStaticMarkup(React.createElement(Connect, value));
  const both = connect();
  assert.match(both, /Allow Bluetooth access in Settings/);
  assert.match(both, /Open settings/);
  assert.ok(both.includes(installNotice));
  actions.get('Open settings')();
  assert.equal(settingsOpened, 1);
  actions.get('Dismiss connection message')();
  const remaining = connect();
  assert.doesNotMatch(remaining, /Allow Bluetooth access|Open settings/);
  assert.ok(remaining.includes(installNotice));
});

test('outdated firmware offers the Bluetooth update and shows its result and progress', async () => {
  const installs = [];
  const release = { version: 'v0.2.2', notes: 'Notes' };
  const session = {
    board: { name: 'BrewPilot', firmware: 'v0.1.5', pcb: '0.3', updateOnly: true, install: async (item) => { installs.push(item); } },
    notice: '', installNotice, reconnecting: false, saved: { id: '0001ABCDEF23', name: 'Kitchen' },
  };
  const outdated = () => renderToStaticMarkup(React.createElement(OutdatedFirmware, {
    session, firmware: { release, error: '', setError: () => {} },
  }));
  const offer = outdated();
  assert.match(offer, /Kitchen.*PCB 0\.3.*Machine ID · 0001ABCDEF23.*Firmware v0\.1\.5 · App test/);
  assert.ok(offer.includes(installNotice));
  await actions.get('Install v0.2.2 over Bluetooth')();
  assert.deepEqual(installs, [release]);
  session.updating = { phase: 'download', version: 'v0.2.2' };
  assert.equal(outdated(), 'v0.2.2: download');
});

test('the machine card names the model only once and opens the name page', () => {
  const { MachineCard } = machineCard;
  const card = (name, onlyUpdate) => renderToStaticMarkup(React.createElement(MachineCard, { onlyUpdate, session: {
    saved: { id: '0001ABCDEF23', name }, snapshot: { model: 'Rancilio S27' }, board: { pcb: '1.0', firmware: 'v0.2.8' },
  } }));
  assert.match(card('Kitchen'), /Kitchen.*Rancilio S27 · PCB 1\.0/);
  assert.equal(card('BrewPilot-S27-0001ABCDEF23').match(/Rancilio S27/g).length, 1);
  assert.doesNotMatch(card('Kitchen', true), /Rename/);
  card('Kitchen');
  actions.get('Rename')();
  assert.deepEqual(pushed, ['/settings/name']);
});

const machines = [{ id: '0001ABCDEF23', name: 'Kitchen' }, { id: '0001ABCDEF24', name: 'Bar' }];

test('the start screen lists machines by name, with IDs only for equal names', () => {
  const show = (props) => renderToStaticMarkup(React.createElement(Connect, {
    notice: '', installNotice: '', restored: true, nearby: [], remembered: [], ...props,
  }));
  const idle = { saved: machines[0], remembered: machines };
  assert.match(show(idle), /Kitchen.*Reconnect.*Search for other machines.*Bar/);
  assert.doesNotMatch(show(idle), /0001ABC/);
  const twins = [machines[0], { ...machines[1], name: 'Kitchen' }];
  assert.match(show({ saved: twins[0], remembered: twins }), /0001ABCDEF23.*0001ABCDEF24/);
  assert.match(show({ connection: { scan: true }, nearby: twins }), /machine 0001ABCDEF23.*0001ABCDEF24/);
  assert.doesNotMatch(show({ connection: { scan: true }, nearby: machines }), /0001ABC/);
  // One twin is out of range, or the app already connects to one.
  const near = show({ connection: { scan: true }, nearby: twins.slice(0, 1), remembered: twins });
  assert.match(near, /machine 0001ABCDEF23/);
  assert.doesNotMatch(near, /0001ABCDEF24/);
  assert.match(show({ connection: twins[1], remembered: twins }), /0001ABCDEF24/);
  assert.match(show({ connection: { scan: true } }), /Searching….*Stop search/);
  assert.match(show({}), /Search for machines/);
});

test('Disconnect never asks', () => {
  const requests = [];
  renderToStaticMarkup(React.createElement(disconnect.Disconnect, { setRequest: (...args) => requests.push(args) }));
  actions.get('Disconnect')();
  assert.deepEqual(requests, [[]]);
});
