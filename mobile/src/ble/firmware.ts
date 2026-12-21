import { md5 } from '@noble/hashes/legacy.js';
import { sha256 } from '@noble/hashes/sha2.js';
import { bytesToHex } from '@noble/hashes/utils.js';

const repo = 'niklasarnitz/brewpilot';

export type Board = {
  machine: 'rancilio-s27' | 'la-cimbali-m29-select';
  pcb: string;
  firmware: string;
  protocol: number;
  networkModes?: boolean;
  id?: string;
  name?: string;
};

export function decodeInfo(bytes: Uint8Array, name: string): Board {
  const info = JSON.parse(new TextDecoder().decode(bytes));
  const model = /^BrewPilot-(S27|M29)-/i.exec(name)?.[1].toUpperCase();
  if (
    (info?.machine !== 'rancilio-s27' && info?.machine !== 'la-cimbali-m29-select') ||
    (model && (model === 'S27') !== (info.machine === 'rancilio-s27')) ||
    (info.id !== undefined && typeof info.id !== 'string') ||
    (info.name !== undefined && typeof info.name !== 'string') ||
    typeof info.pcb !== 'string' ||
    !/^\d+(?:\.\d+)+$/.test(info.pcb) ||
    typeof info.firmware !== 'string' ||
    !/^[\w.+-]+$/.test(info.firmware) ||
    !Number.isInteger(info.protocol) ||
    info.protocol < 1
  )
    throw new Error('Invalid machine information');
  return info;
}

// signatureUrl is set for boards that need a signed image (protocol 2 and newer).
export type Release = {
  version: string;
  notes: string;
  url: string;
  digest: string;
  size: number;
  signatureUrl?: string;
};
export const signatureSize = 64;
type GithubRelease = {
  tag_name: string;
  draft: boolean;
  prerelease: boolean;
  body: string | null;
  assets: { name: string; state: string; digest: string; size: number }[];
};

function compare(a: string, b: string) {
  const left = a.slice(1).split('.').map(Number);
  const right = b.slice(1).split('.').map(Number);
  return left[0] - right[0] || left[1] - right[1] || left[2] - right[2];
}

export function availableRelease(board: Board, releases: GithubRelease[]): Release | undefined {
  const stable = /^v\d+\.\d+\.\d+$/;
  const installed = board.firmware.match(/^v\d+\.\d+\.\d+(?=$|-dirty$|-\d+-g[0-9a-f]+)/)?.[0];
  let latest: Release | undefined;
  for (const { tag_name: tag, draft, prerelease, body, assets } of releases) {
    if (draft || prerelease || !tag.startsWith('fw-')) continue;
    const version = tag.slice(3);
    if (!stable.test(version) || (latest && compare(version, latest.version) <= 0)) continue;
    if (installed && compare(version, installed) <= 0) continue;
    const name = `BrewPilot-${board.machine}-pcb-${board.pcb}-${tag}.bin`;
    const asset = assets.find((item) => item.name === name && item.state === 'uploaded');
    if (!asset || !/^sha256:[0-9a-f]{64}$/.test(asset.digest) || asset.size < 0x160) continue;
    // A raw ECDSA P-256 signature (r, s) next to the image. Protocol 1 boards do not check it.
    const signed =
      board.protocol >= 2 &&
      assets.some(
        (item) => item.name === `${name}.sig` && item.state === 'uploaded' && item.size === signatureSize,
      );
    if (board.protocol >= 2 && !signed) continue;
    latest = {
      version,
      notes: body?.trim() || 'No release notes were provided.',
      url: `https://github.com/${repo}/releases/download/${tag}/${name}`,
      digest: asset.digest,
      size: asset.size,
      ...(signed && {
        signatureUrl: `https://github.com/${repo}/releases/download/${tag}/${name}.sig`,
      }),
    };
  }
  return latest;
}

export async function checkAndroidUpdate(installed: string, signal: AbortSignal) {
  let latest;
  for (const { tag_name: tag, draft, prerelease, assets } of await githubReleases(signal)) {
    if (draft || prerelease || !/^fw-v\d+\.\d+\.\d+$/.test(tag)) continue;
    for (const { name, state, size } of assets) {
      const version = name.match(/^brewpilot-(\d+\.\d+\.\d+)-[0-9a-f]{7}\.apk$/)?.[1];
      if (!version || state !== 'uploaded' || !(size > 0)) continue;
      if (compare(`v${version}`, `v${latest?.version ?? installed}`) > 0) {
        latest = { version, url: `https://github.com/${repo}/releases/download/${tag}/${name}` };
      }
    }
  }
  return latest;
}

export async function checkReleases(board: Board, signal: AbortSignal) {
  return availableRelease(board, await githubReleases(signal));
}

async function githubReleases(signal: AbortSignal) {
  const releases: GithubRelease[] = [];
  for (let page = 1; ; page++) {
    const response = await fetch(
      `https://api.github.com/repos/${repo}/releases?per_page=100&page=${page}`,
      { signal },
    );
    if (!response.ok) throw new Error('Could not check GitHub releases.');
    const batch: GithubRelease[] = await response.json();
    releases.push(...batch);
    if (batch.length < 100) return releases;
  }
}

export function verifyImage(board: Board, release: Release, image: Uint8Array) {
  const target = `BrewPilot image: machine=${board.machine} pcb=${board.pcb}`;
  if (
    image.length !== release.size ||
    image[0] !== 0xe9 ||
    new TextDecoder().decode(image.subarray(0x120, 0x160)) !== target.padEnd(64, '\0') ||
    `sha256:${bytesToHex(sha256(image))}` !== release.digest
  )
    throw new Error('Firmware verification failed. Nothing was installed.');
  return board.protocol < 2 ? md5(image) : undefined; // Protocol 1 still requires an MD5 checksum.
}
