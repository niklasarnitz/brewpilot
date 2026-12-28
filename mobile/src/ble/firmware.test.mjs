import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import test from 'node:test';
import { availableRelease, checkAndroidUpdate, checkReleases, decodeInfo, verifyImage } from '@/ble/firmware';

const board = { protocol: 4, machine: 'rancilio-s27', pcb: '0.3', firmware: 'v1.9.0' };
const info = Buffer.from(JSON.stringify(board));
const asset = { state: 'uploaded', size: 400, digest: `sha256:${'a'.repeat(64)}` };

function release(version, { machine, pcb } = board) {
  const tag = `fw-v${version}`;
  const name = `BrewPilot-${machine}-pcb-${pcb}-${tag}.bin`;
  return {
    tag_name: tag,
    draft: false,
    prerelease: false,
    body: `Notes for ${version}`,
    assets: [{ ...asset, name }, { state: 'uploaded', size: 64, name: `${name}.sig` }],
  };
}

test('board info keeps the factory ID and machine model independent of the display name', () => {
  assert.deepEqual(decodeInfo(info), board);
  const renamed = { ...board, protocol: 3, id: '0001ABCDEF23', name: 'BrewPilot-M29-ABCDEFAABBCC' };
  assert.deepEqual(decodeInfo(Buffer.from(JSON.stringify(renamed))), renamed);
  assert.throws(() => decodeInfo(Buffer.from(JSON.stringify({ ...renamed, id: 123 }))));
  assert.throws(() => decodeInfo(Buffer.from('{')));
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

const apk = (version) => ({ ...asset, name: `brewpilot-${version}-ef90c3d.apk` });

test('Android updates use the newest published APK version, independent of firmware versions', async (t) => {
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
      url.endsWith('page=1') ? Array.from({ length: 100 }, () => ({ tag_name: 'v0.3' })) : [release('2.0.0')],
  }));
  assert.equal((await checkReleases(board, signal)).version, 'v2.0.0');
  fetch.mock.mockImplementation(async () => ({ ok: false }));
  await assert.rejects(checkReleases(board, signal), /GitHub/);
});

test('verify the ESP32 target field and GitHub digest', () => {
  const image = Buffer.alloc(400);
  image[0] = 0xE9;
  image.write('BrewPilot image: machine=rancilio-s27 pcb=0.3', 0x120);
  const download = {
    ...asset,
    digest: `sha256:${createHash('sha256').update(image).digest('hex')}`,
  };
  assert.doesNotThrow(() => verifyImage(board, download, image));
  assert.throws(() => verifyImage({ ...board, pcb: '0.4' }, download, image));
  image[399] = 1;
  assert.throws(() => verifyImage(board, download, image));
});

test('offers a release only when its .sig sits next to the image', () => {
  const withoutSig = (version) => {
    const r = release(version);
    r.assets.pop();
    return r;
  };
  assert.equal(availableRelease(board, [withoutSig('2.0.0')]), undefined);
  // A newer unsigned release does not hide an older signed one.
  const update = availableRelease(board, [withoutSig('3.0.0'), release('2.0.0')]);
  assert.equal(update.version, 'v2.0.0');
  assert.ok(update.signatureUrl.endsWith('/fw-v2.0.0/BrewPilot-rancilio-s27-pcb-0.3-fw-v2.0.0.bin.sig'));
  // A signature of the wrong size, or one that is not uploaded, does not count.
  const pending = release('2.0.0');
  pending.assets[1].size = 63;
  assert.equal(availableRelease(board, [pending]), undefined);
  pending.assets[1].size = 64;
  pending.assets[1].state = 'new';
  assert.equal(availableRelease(board, [pending]), undefined);
});
