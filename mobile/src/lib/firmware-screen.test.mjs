import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import test from 'node:test';
import React from 'react';
import * as jsxRuntime from 'react/jsx-runtime';
import { renderToStaticMarkup } from 'react-dom/server';
import ts from 'typescript';
import { bootedAfterTransfer, installFailure } from './ble-install.ts';

// Render the actual route without loading native navigation, BLE or Skia in Node.
const context = React.createContext(null);
const source = readFileSync(new URL('../app/settings/firmware.tsx', import.meta.url), 'utf8');
const { outputText } = ts.transpileModule(source, { compilerOptions: {
  jsx: ts.JsxEmit.ReactJSX, module: ts.ModuleKind.CommonJS,
} });
const exports = {};
new Function('require', 'exports', outputText)((name) => {
  switch (name) {
    case 'react': return React;
    case 'react/jsx-runtime': return jsxRuntime;
    case 'react-native': return {};
    case 'expo-router': return { Stack: { Screen: () => null } };
    case '@/context/machine': return { MachineContext: context };
    case '@/components/ui/card': return { Card: 'section' };
    case '@/components/ui/settings-scroll': return { SettingsScroll: ({ children }) => children };
    case '@/components/ui/text': return { Text: ({ children }) => children };
    case '@/components/ui/action': return { Action: ({ label }) => label };
    case '@/components/update-progress': return { Installation: ({ progress, version }) => `${version}: ${progress.phase}` };
    case '@/lib/activities': return { isBusy: () => false };
    case '@/lib/app-build': return { appBuild: 'test' };
    case '@/lib/confirm-change': return {};
    case '@/lib/lan-firmware': return {};
    default: throw new Error(`Unexpected module: ${name}`);
  }
}, exports);

function render(updating, release) {
  return renderToStaticMarkup(React.createElement(context, { value: {
    snapshot: { uptime: 42 }, updating, firmware: { release }, lanFirmware: {},
  } }, React.createElement(exports.default)));
}

test('the firmware route retains the install version after the BLE release check disappears', () => {
  const updating = { phase: 'installed', version: 'v1.2.3' };
  assert.match(render(updating, { version: 'v1.2.3' }), /v1\.2\.3: installed/);
  assert.match(render(updating), /v1\.2\.3: installed/);
  assert.match(render(updating, { version: 'v9.8.7' }), /v1\.2\.3: installed/);
  assert.doesNotMatch(render(undefined), /installed/i);
});

test('a BLE or LAN status read must show a new boot before checking the installed version', () => {
  assert.equal(bootedAfterTransfer(10000, 20250, 100), false);
  assert.equal(bootedAfterTransfer(10000, 20250, 10), false);
  assert.equal(bootedAfterTransfer(10000, 21000, 10), false);
  assert.equal(bootedAfterTransfer(10000, 21001, 10), true);
});

test('restart verification distinguishes confirmation, rollback, and no reconnect', () => {
  assert.equal(installFailure('v1.2.3', 'v1.2.3'), '');
  assert.match(installFailure('v1.2.3', 'v1.1.0'), /Expected v1\.2\.3; the machine is running v1\.1\.0/);
  assert.match(installFailure('v1.2.3'), /Could not confirm that v1\.2\.3 booted/);
});
