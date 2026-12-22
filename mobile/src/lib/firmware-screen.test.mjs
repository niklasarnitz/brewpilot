import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import test from 'node:test';
import React from 'react';
import * as jsxRuntime from 'react/jsx-runtime';
import { renderToStaticMarkup } from 'react-dom/server';
import ts from 'typescript';
import * as protocol from '../ble/protocol.ts';

// Render the actual components without loading native navigation, BLE or Skia in Node.
const context = React.createContext(null);
const childrenOnly = ({ children }) => children;
const actions = new Map();
let settingsOpened = 0;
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
      Pressable: ({ accessibilityLabel, onPress, children }) => button(accessibilityLabel, onPress, children),
      Linking: { openSettings: () => { settingsOpened++; } },
    };
    case 'react-native-reanimated': return { useReducedMotion: () => false };
    case 'expo-router': return { Stack: { Screen: ({ options }) => jsxRuntime.jsx('div', {
      'data-header': String(options.headerShown), 'data-gesture': String(options.gestureEnabled),
    }) } };
    case '@/context/machine': return { MachineContext: context };
    case '@/ble/protocol': return protocol;
    case '@/components/steam': return { Steam: () => null };
    case '@/components/ui/card': return { Card: 'section' };
    case '@/components/ui/field': return { Field: () => null };
    case '@/components/ui/image': return { Image: () => null };
    case '@/components/ui/notice': return { Notice };
    case '@/components/ui/settings-scroll': return { SettingsScroll: childrenOnly };
    case '@/components/ui/text': return { Text: childrenOnly };
    case '@/components/machine/bluetooth-firmware': return bluetoothFirmware;
    case '@/components/ui/action': return { Action: ({ label, run }) => button(label, run, label) };
    case '@/components/update-progress': return { Installation: ({ progress, version }) => `${version}: ${progress.phase}` };
    case '@/lib/activities': return { isBusy: () => false };
    case '@/lib/app-build': return { appBuild: 'test' };
    case '@/lib/confirm-change': return {};
    case '@/lib/lan-firmware': return {};
    case '@/theme/colors': return { useColors: () => ({}) };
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

const bluetoothFirmware = loadComponent('../components/machine/bluetooth-firmware.tsx');
const firmware = loadComponent('../app/settings/firmware.tsx').default;
const { Notice } = loadComponent('../components/ui/notice.tsx');
const { Banner } = loadComponent('../components/machine/banner.tsx');
const { Connect } = loadComponent('../components/connect.tsx');
const { OutdatedFirmware } = loadComponent('../components/outdated-firmware.tsx');

function render(updating, release) {
  return renderToStaticMarkup(React.createElement(context, { value: {
    snapshot: { uptime: 42 }, updating, firmware: { release }, lanFirmware: {},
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
    notice: '', installNotice, reconnecting: false,
  };
  const outdated = () => renderToStaticMarkup(React.createElement(OutdatedFirmware, {
    session, firmware: { release, error: '', setError: () => {} },
  }));
  const offer = outdated();
  assert.match(offer, /Installed v0\.1\.5/);
  assert.ok(offer.includes(installNotice));
  await actions.get('Install v0.2.2 over Bluetooth')();
  assert.deepEqual(installs, [release]);
  session.updating = { phase: 'download', version: 'v0.2.2' };
  assert.equal(outdated(), 'v0.2.2: download');
});
