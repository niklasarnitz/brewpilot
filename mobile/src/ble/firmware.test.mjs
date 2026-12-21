import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import test from 'node:test';
import { availableRelease, checkAndroidUpdate, checkReleases, decodeInfo, verifyImage } from './firmware.ts';
import {
  backflush,
  capabilities,
  doses,
  history,
  infoId,
  logs,
  network,
  networkConfig,
  networkTlsIssue,
  scale,
  telemetry,
} from './protocol.ts';

const board = { protocol: 1, machine: 'rancilio-s27', pcb: '0.3', firmware: 'v1.9.0' };
const info = Buffer.from(JSON.stringify(board));
const asset = { state: 'uploaded', size: 400, digest: `sha256:${'a'.repeat(64)}` };

function release(version, { machine, pcb } = board) {
  const tag = `fw-v${version}`;
  return {
    tag_name: tag,
    draft: false,
    prerelease: false,
    body: `Notes for ${version}`,
    assets: [{ ...asset, name: `BrewPilot-${machine}-pcb-${pcb}-${tag}.bin` }],
  };
}

test('board info keeps the factory ID and machine model independent of the display name', () => {
  assert.deepEqual(decodeInfo(info), board);
  const renamed = { ...board, protocol: 3, id: '0001ABCDEF23', name: 'BrewPilot-M29-ABCDEFAABBCC' };
  assert.deepEqual(decodeInfo(Buffer.from(JSON.stringify(renamed))), renamed);
  assert.throws(() => decodeInfo(Buffer.from(JSON.stringify({ ...renamed, id: 123 }))));
  assert.throws(() => decodeInfo(Buffer.from('{')));
});

test('show only controls available on the connected board and protocol', () => {
  const characteristic = (uuid) => ({ uuid, isReadable: true, isWritableWithResponse: true });
  const control = characteristic('6e400008-b5a3-f393-e0a9-e50e24dcca9e');
  const data = { uuid: '6e400009-b5a3-f393-e0a9-e50e24dcca9e', isWritableWithoutResponse: true };
  const services = [
    characteristic(infoId),
    characteristic(backflush),
    characteristic(scale),
    { uuid: network, isReadable: true },
    { uuid: logs.toUpperCase(), isNotifiable: true },
    control,
    data,
  ];
  assert.deepEqual(capabilities(services, 1), {
    statusFeed: telemetry,
    backflush: true,
    scale: false,
    scaleFeed: scale,
    program: false,
    network: false,
    networkConfig: false,
    networkTlsIssue: false,
    logs: true,
    doses: false,
    history: false,
    ota: true,
  });
  const added = [doses, history].map((uuid) => ({ ...characteristic(uuid), isNotifiable: true }));
  assert.deepEqual(capabilities(added, 1), { ...capabilities(added, 1), doses: true, history: true });
  assert.equal(capabilities(added.map((c) => ({ ...c, isNotifiable: false })), 1).doses, false);
  assert.equal(capabilities([...services, ...added], 2).history, true);
  assert.equal(capabilities([...services, ...added], 3).history, true);
  assert.equal(capabilities([...services, ...added], 4).history, false);
  const configurable = [characteristic(network), { uuid: networkConfig, isReadable: true }];
  assert.equal(capabilities(configurable).networkConfig, true);
  assert.equal(capabilities(configurable.slice(0, 1)).networkConfig, false);
  assert.equal(capabilities(configurable).networkTlsIssue, false);
  assert.equal(capabilities([...configurable, { uuid: networkTlsIssue, isReadable: true }]).networkTlsIssue, true);
  assert.equal(capabilities(services.slice(0, -1), 1).ota, false);
  assert.equal(capabilities(services, 2).ota, true);
  assert.equal(capabilities(services, 4).backflush, false);
  assert.equal(capabilities(services, 3).ota, true);
  assert.equal(capabilities(services, 4).ota, false);
  assert.equal(capabilities(services).ota, false);
  assert.equal(capabilities([characteristic(backflush)]).backflush, true);
});

test('pick the highest compatible stable version and its own changelog', () => {
  const releases = [
    { tag_name: 'v0.3' },
    release('3.0.0', { ...board, pcb: '0.30' }),
    release('2.0.0', { ...board, machine: 'la-cimbali-m29-select' }),
    { ...release('1.14.0'), draft: true },
    { ...release('1.13.0'), prerelease: true },
    release('1.11.0-rc.1'),
    release('1.10.0'),
    release('1.9.9'),
    release('1.8.0'),
  ];
  const update = availableRelease(board, releases);
  assert.equal(update.version, 'v1.10.0');
  assert.equal(update.notes, 'Notes for 1.10.0');
  assert.ok(update.url.endsWith('/fw-v1.10.0/BrewPilot-rancilio-s27-pcb-0.3-fw-v1.10.0.bin'));
  for (const firmware of ['v1.10.0', 'v1.11.0', 'v1.10.0-2-gabc123-dirty'])
    assert.equal(availableRelease({ ...board, firmware }, releases), undefined);
});

test('Android updates use the newest published APK version, independent of firmware versions', async (t) => {
  const apk = (version) => ({ ...asset, name: `brewpilot-${version}-ef90c3d.apk` });
  const releases = [
    release('9.0.0'),
    { ...release('8.0.0'), assets: [apk('2.0.0')], draft: true },
    { ...release('7.0.0'), assets: [apk('2.0.0')], prerelease: true },
    { ...release('6.0.0'), assets: [{ ...apk('2.0.0'), state: 'starter' }, apk('3.0.0-beta')] },
    { ...release('5.0.0'), assets: [apk('0.10.0')] },
    { ...release('4.0.0'), assets: [apk('0.9.9')] },
  ];
  t.mock.method(globalThis, 'fetch', async () => ({ ok: true, json: async () => releases }));
  const signal = new AbortController().signal;
  assert.deepEqual(await checkAndroidUpdate('0.9.0', signal), {
    version: '0.10.0',
    url: 'https://github.com/niklasarnitz/brewpilot/releases/download/fw-v5.0.0/brewpilot-0.10.0-ef90c3d.apk',
  });
  assert.equal(await checkAndroidUpdate('0.10.0', signal), undefined);
  assert.equal(await checkAndroidUpdate('1.0.0', signal), undefined);
});

test('look beyond the first page and distinguish offline from no match', async (t) => {
  const signal = new AbortController().signal;
  const fetch = t.mock.method(globalThis, 'fetch', async (url) => ({
    ok: true,
    json: async () =>
      url.endsWith('page=1') ? Array(100).fill({ tag_name: 'v0.3' }) : [release('2.0.0')],
  }));
  assert.equal((await checkReleases(board, signal)).version, 'v2.0.0');
  fetch.mock.mockImplementation(async () => ({ ok: false }));
  await assert.rejects(checkReleases(board, signal), /GitHub/);
});

test('verify the ESP32 target field and GitHub digest, returning MD5 only for protocol 1', () => {
  const image = Buffer.alloc(400);
  image[0] = 0xe9;
  image.write('BrewPilot image: machine=rancilio-s27 pcb=0.3', 0x120);
  const download = {
    ...asset,
    digest: `sha256:${createHash('sha256').update(image).digest('hex')}`,
  };
  assert.deepEqual(
    Buffer.from(verifyImage(board, download, image)),
    createHash('md5').update(image).digest(),
  );
  assert.equal(verifyImage({ ...board, protocol: 2 }, download, image), undefined);
  assert.throws(() => verifyImage({ ...board, pcb: '0.4' }, download, image));
  image[399] = 1;
  assert.throws(() => verifyImage(board, download, image));
});

test('protocol 2 offers a release only when its .sig sits next to the image', () => {
  const signed = { ...board, protocol: 2 };
  const withSig = (version, size = 64) => {
    const r = release(version);
    return { ...r, assets: [...r.assets, { ...asset, size, name: `${r.assets[0].name}.sig` }] };
  };
  // No signature: nothing to offer, but protocol 1 does not need one.
  assert.equal(availableRelease(signed, [release('2.0.0')]), undefined);
  assert.equal(availableRelease(board, [release('2.0.0')]).signatureUrl, undefined);
  // A newer unsigned release does not hide an older signed one.
  const update = availableRelease(signed, [release('3.0.0'), withSig('2.0.0')]);
  assert.equal(update.version, 'v2.0.0');
  assert.ok(update.signatureUrl.endsWith('/fw-v2.0.0/BrewPilot-rancilio-s27-pcb-0.3-fw-v2.0.0.bin.sig'));
  // A signature of the wrong size, or one that is not uploaded, does not count.
  assert.equal(availableRelease(signed, [withSig('2.0.0', 63)]), undefined);
  const pending = withSig('2.0.0');
  pending.assets[1].state = 'new';
  assert.equal(availableRelease(signed, [pending]), undefined);
});
