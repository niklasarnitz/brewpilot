import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import test from 'node:test';
import { availableRelease, checkReleases, checkSignature, decodeInfo, verifyImage } from './firmware.ts';
import {
  backflush,
  capabilities,
  doses,
  history,
  infoId,
  logs,
  network,
  networkConfig,
  scale,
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

test('board information must agree with the scanned model', () => {
  assert.deepEqual(decodeInfo(info, 'BrewPilot-S27-AABBCCDDEEFF'), board);
  assert.throws(() => decodeInfo(info, 'BrewPilot-M29-AABBCCDDEEFF'));
  assert.throws(() => decodeInfo(Buffer.from('{'), 'BrewPilot-S27-AABBCCDDEEFF'));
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
    backflush: true,
    scale: false,
    network: false,
    networkConfig: false,
    logs: true,
    doses: false,
    history: false,
    ota: true,
  });
  const added = [doses, history].map((uuid) => ({ ...characteristic(uuid), isNotifiable: true }));
  assert.deepEqual(capabilities(added, 1), { ...capabilities(added, 1), doses: true, history: true });
  assert.equal(capabilities(added.map((c) => ({ ...c, isNotifiable: false })), 1).doses, false);
  assert.equal(capabilities([...services, ...added], 2).history, true);
  assert.equal(capabilities([...services, ...added], 3).history, false);
  const configurable = [characteristic(network), { uuid: networkConfig, isReadable: true }];
  assert.equal(capabilities(configurable).networkConfig, true);
  assert.equal(capabilities(configurable.slice(0, 1)).networkConfig, false);
  assert.equal(capabilities(services.slice(0, -1), 1).ota, false);
  assert.equal(capabilities(services, 2).ota, true);
  assert.equal(capabilities(services, 3).backflush, false);
  assert.equal(capabilities(services, 3).ota, false);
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

test('verify the ESP32 target field and GitHub digest before generating the OTA checksum', () => {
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
  assert.equal(checkSignature(new Uint8Array(64)).length, 64);
  assert.throws(() => checkSignature(new Uint8Array(63)));
});
