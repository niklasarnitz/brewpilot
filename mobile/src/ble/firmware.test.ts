import { createHash } from 'node:crypto';
import { expect, test, vi } from 'vitest';
import { availableRelease, type Board, checkAndroidUpdate, checkReleases, decodeInfo, type Release, verifyImage } from '@/ble/firmware';
import { assert } from '@/test/assert';

const board: Board = { protocol: 4, machine: 'rancilio-s27', pcb: '0.3', firmware: 'v1.9.0' };
const info = Buffer.from(JSON.stringify(board));
const asset = { state: 'uploaded', size: 400, digest: `sha256:${'a'.repeat(64)}` };

function release(version: string, { machine, pcb }: Board = board) {
  const tag = `fw-v${version}`;
  const name = `BrewPilot-${machine}-pcb-${pcb}-${tag}.bin`;
  return {
    tag_name: tag,
    draft: false,
    prerelease: false,
    body: `Notes for ${version}`,
    assets: [{ ...asset, name }, { state: 'uploaded', size: 64, digest: '', name: `${name}.sig` }],
  };
}

test('board info keeps the factory ID and machine model independent of the display name', () => {
  assert.deepStrictEqual(decodeInfo(info), board);
  const renamed = { ...board, protocol: 3, id: '0001ABCDEF23', name: 'BrewPilot-M29-ABCDEFAABBCC' };
  assert.deepStrictEqual(decodeInfo(Buffer.from(JSON.stringify(renamed))), renamed);
  assert.throws(() => decodeInfo(Buffer.from(JSON.stringify({ ...renamed, id: 123 }))));
  assert.throws(() => decodeInfo(Buffer.from('{')));
});


test('pick the highest compatible stable version and its own changelog', () => {
  const releases = [
    { tag_name: 'v0.3', draft: false, prerelease: false, body: null, assets: [] },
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
  assert.isDefined(update);
  assert.strictEqual(update.version, 'v1.10.0');
  assert.strictEqual(update.notes, 'Notes for 1.10.0');
  assert.ok(update.url.endsWith('/fw-v1.10.0/BrewPilot-rancilio-s27-pcb-0.3-fw-v1.10.0.bin'));
  for (const firmware of ['v1.10.0', 'v1.11.0', 'v1.10.0-2-gabc123-dirty'])
    assert.strictEqual(availableRelease({ ...board, firmware }, releases), undefined);
});

const apk = (version: string) => ({ ...asset, name: `brewpilot-${version}-ef90c3d.apk` });

test('Android updates use the newest published APK version, independent of firmware versions', async () => {
  const releases = [
    release('9.0.0'),
    { ...release('8.0.0'), assets: [apk('2.0.0')], draft: true },
    { ...release('7.0.0'), assets: [apk('2.0.0')], prerelease: true },
    { ...release('6.0.0'), assets: [{ ...apk('2.0.0'), state: 'starter' }, apk('3.0.0-beta')] },
    { ...release('5.0.0'), assets: [apk('0.10.0')] },
    { ...release('4.0.0'), assets: [apk('0.9.9')] },
  ];
  vi.spyOn(globalThis, 'fetch').mockImplementation(async () => Response.json(releases));
  const signal = new AbortController().signal;
  assert.deepStrictEqual(await checkAndroidUpdate('0.9.0', signal), {
    version: '0.10.0',
    url: 'https://github.com/niklasarnitz/brewpilot/releases/download/fw-v5.0.0/brewpilot-0.10.0-ef90c3d.apk',
  });
  assert.strictEqual(await checkAndroidUpdate('0.10.0', signal), undefined);
  assert.strictEqual(await checkAndroidUpdate('1.0.0', signal), undefined);
});

test('look beyond the first page and distinguish offline from no match', async () => {
  const signal = new AbortController().signal;
  const fetch = vi.spyOn(globalThis, 'fetch').mockImplementation(async (url) =>
    Response.json(typeof url === 'string' && url.endsWith('page=1')
      ? Array.from({ length: 100 }, () => ({ tag_name: 'v0.3' })) : [release('2.0.0')]));
  assert.strictEqual((await checkReleases(board, signal))?.version, 'v2.0.0');
  fetch.mockImplementation(async () => new Response(null, { status: 500 }));
  await expect(checkReleases(board, signal)).rejects.toThrow(/GitHub/);
});

test('verify the ESP32 target field and GitHub digest', () => {
  const image = Buffer.alloc(400);
  image[0] = 0xE9;
  image.write('BrewPilot image: machine=rancilio-s27 pcb=0.3', 0x120);
  const download: Release = {
    ...asset,
    digest: `sha256:${createHash('sha256').update(image).digest('hex')}`,
    notes: '',
    signatureUrl: '',
    url: '',
    version: '',
  };
  assert.doesNotThrow(() => verifyImage(board, download, image));
  assert.throws(() => verifyImage({ ...board, pcb: '0.4' }, download, image));
  image[399] = 1;
  assert.throws(() => verifyImage(board, download, image));
});

test('offers a release only when its .sig sits next to the image', () => {
  const withoutSig = (version: string) => {
    const r = release(version);
    r.assets.pop();
    return r;
  };
  assert.strictEqual(availableRelease(board, [withoutSig('2.0.0')]), undefined);
  // A newer unsigned release does not hide an older signed one.
  const update = availableRelease(board, [withoutSig('3.0.0'), release('2.0.0')]);
  assert.isDefined(update);
  assert.strictEqual(update.version, 'v2.0.0');
  assert.ok(update.signatureUrl.endsWith('/fw-v2.0.0/BrewPilot-rancilio-s27-pcb-0.3-fw-v2.0.0.bin.sig'));
  // A signature of the wrong size, or one that is not uploaded, does not count.
  const pending = release('2.0.0');
  pending.assets[1].size = 63;
  assert.strictEqual(availableRelease(board, [pending]), undefined);
  pending.assets[1].size = 64;
  pending.assets[1].state = 'new';
  assert.strictEqual(availableRelease(board, [pending]), undefined);
});
