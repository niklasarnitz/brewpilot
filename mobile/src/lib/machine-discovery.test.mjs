import test from 'node:test';
import assert from 'node:assert/strict';
import { machineDiscovery } from './machine-discovery.ts';

test('BLE and LAN merge by hardware ID even when machines share a name', () => {
  const discovery = machineDiscovery();
  discovery.observe({ id: 'a', name: 'BrewPilot', transport: 'ble', address: 'radio-a', observedAt: 1, expiresAt: 30 });
  discovery.observe({ id: 'b', name: 'BrewPilot', transport: 'lan', address: '10.0.0.9', observedAt: 2, expiresAt: 25 });
  discovery.observe({ id: 'a', name: 'BrewPilot', transport: 'lan', address: '10.0.0.7', observedAt: 3, expiresAt: 20 });

  assert.deepEqual(discovery.list(4), [
    {
      id: 'a', name: 'BrewPilot', endpoints: [
        { transport: 'lan', address: '10.0.0.7', expiresAt: 20 },
        { transport: 'ble', address: 'radio-a', expiresAt: 30 },
      ],
    },
    { id: 'b', name: 'BrewPilot', endpoints: [{ transport: 'lan', address: '10.0.0.9', expiresAt: 25 }] },
  ]);
});

test('the endpoint list drops a superseded LAN address and falls back at expiry', () => {
  const discovery = machineDiscovery();
  discovery.observe({ id: 'a', name: 'Renamed', transport: 'lan', address: '10.0.0.8', observedAt: 8, expiresAt: 20 });
  discovery.observe({ id: 'a', name: 'Old name', transport: 'lan', address: '10.0.0.7', observedAt: 2, expiresAt: 35 });
  discovery.observe({ id: 'a', name: 'Old name', transport: 'ble', address: 'radio-a', observedAt: 5, expiresAt: 30 });
  assert.deepEqual(discovery.list(19)[0], {
    id: 'a', name: 'Renamed', endpoints: [
      { transport: 'lan', address: '10.0.0.8', expiresAt: 20 },
      { transport: 'ble', address: 'radio-a', expiresAt: 30 },
    ],
  });
  assert.deepEqual(discovery.list(20)[0].endpoints, [{ transport: 'ble', address: 'radio-a', expiresAt: 30 }]);
  assert.deepEqual(discovery.list(30), [{ id: 'a', name: 'Renamed', endpoints: [] }]);
});

test('LAN address reuse invalidates the previous owner even after the new claim expires', () => {
  const discovery = machineDiscovery();
  discovery.observe({ id: 'a', transport: 'lan', address: '10.0.0.6', observedAt: 1, expiresAt: 50 });
  discovery.observe({ id: 'b', transport: 'lan', address: '10.0.0.7', observedAt: 8, expiresAt: 20 });
  discovery.observe({ id: 'a', transport: 'lan', address: '10.0.0.7', observedAt: 5, expiresAt: 30 });

  const endpoints = (id, now) => discovery.list(now).find((item) => item.id === id).endpoints;
  assert.deepEqual(endpoints('b', 19), [{ transport: 'lan', address: '10.0.0.7', expiresAt: 20 }]);
  assert.deepEqual(endpoints('a', 19), []);
  assert.deepEqual(endpoints('a', 21), []);
  assert.deepEqual(endpoints('b', 21), []);
  discovery.observe({ id: 'a', transport: 'lan', address: '10.0.0.7', observedAt: 22, expiresAt: 35 });
  assert.deepEqual(endpoints('a', 22), [{ transport: 'lan', address: '10.0.0.7', expiresAt: 35 }]);
});

test('remembered machines have no endpoints until rediscovered by ID', () => {
  const restarted = machineDiscovery([{ id: 'a', name: 'BrewPilot' }]);
  restarted.observe({ id: 'b', name: 'BrewPilot', transport: 'lan', address: '10.0.0.9', observedAt: 2, expiresAt: 30 });
  assert.deepEqual(restarted.list(3)[0], { id: 'a', name: 'BrewPilot', endpoints: [] });
  restarted.observe({ id: 'a', name: 'Kitchen', transport: 'ble', address: 'new-radio', observedAt: 4, expiresAt: 30 });
  assert.deepEqual(restarted.list(5)[0], {
    id: 'a', name: 'Kitchen', endpoints: [{ transport: 'ble', address: 'new-radio', expiresAt: 30 }],
  });
});
