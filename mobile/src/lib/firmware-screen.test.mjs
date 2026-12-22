import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import test from 'node:test';
import React from 'react';
import * as jsxRuntime from 'react/jsx-runtime';
import { renderToStaticMarkup } from 'react-dom/server';
import ts from 'typescript';

// Render the actual components without loading native navigation, BLE or Skia in Node.
const context = React.createContext(null);
const childrenOnly = ({ children }) => children;
function requireNative(name) {
  switch (name) {
    case 'react': return React;
    case 'react/jsx-runtime': return jsxRuntime;
    case 'react-native': return { View: childrenOnly, Pressable: childrenOnly };
    case 'expo-router': return { Stack: { Screen: ({ options }) => jsxRuntime.jsx('div', {
      'data-header': String(options.headerShown), 'data-gesture': String(options.gestureEnabled),
    }) } };
    case '@/context/machine': return { MachineContext: context };
    case '@/components/ui/card': return { Card: 'section' };
    case '@/components/ui/settings-scroll': return { SettingsScroll: childrenOnly };
    case '@/components/ui/text': return { Text: childrenOnly };
    case '@/components/ui/action': return { Action: ({ label }) => label };
    case '@/components/update-progress': return { Installation: ({ progress, version }) => `${version}: ${progress.phase}` };
    case '@/lib/activities': return { isBusy: () => false };
    case '@/lib/app-build': return { appBuild: 'test' };
    case '@/lib/confirm-change': return {};
    case '@/lib/lan-firmware': return {};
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

const firmware = loadComponent('../app/settings/firmware.tsx').default;
const { Banner } = loadComponent('../components/machine/banner.tsx');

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

test('the reconnect banner exposes a final install failure even while recovery continues', () => {
  const installNotice = 'Could not confirm that v1.2.3 booted.';
  const banner = (value) => renderToStaticMarkup(React.createElement(context, { value }, React.createElement(Banner)));
  assert.match(banner({ notice: '', reconnecting: true }), /Reconnecting/);
  for (const reconnecting of [true, false]) {
    const rendered = banner({ notice: 'Machine unavailable', installNotice, reconnecting });
    assert.match(rendered, /Could not confirm that v1\.2\.3 booted/);
    assert.match(rendered, /Dismiss/);
    assert.doesNotMatch(rendered, /Reconnecting|Machine unavailable/);
  }
});
