"""Package the OTA application from each PlatformIO environment, never the merged flash image.

Every image is signed (tools/sign-firmware.py) with the key from FIRMWARE_SIGNING_KEY or ~/.brewpilot-keys, so a
release gets one .bin and one .bin.sig per image, plus firmware.json, which tells running machines about all of
them. RELEASE_NOTES supplies its notes. --collect-history derives older candidates from GitHub release
metadata and downloads only retained detached signatures, without access to the build signing key.
Without a key nothing is packaged."""

import configparser
import importlib.util
import json
import os
from itertools import product
from pathlib import Path
import re
import shutil
import subprocess
import sys

spec = importlib.util.spec_from_file_location('sign_firmware', Path(__file__).with_name('sign-firmware.py'))
signer = importlib.util.module_from_spec(spec)
spec.loader.exec_module(signer)


def stable_version(tag):
    if not isinstance(tag, str):
        return None
    match = re.fullmatch(r'fw-v(0|[1-9]\d*)\.(0|[1-9]\d*)\.(0|[1-9]\d*)', tag)
    if match:
        version = tuple(map(int, match.groups()))
        if max(version) <= 0xffffffff:
            return version
    return None


def image_target(name, tag):
    return re.fullmatch(r'BrewPilot-([a-z0-9-]+)-pcb-(\d+(?:\.\d+)+)-' + re.escape(tag) + r'\.bin', name)


def retain_releases(tag, current_sizes, candidates):
    """Keep only images that can win for some slot capacity, newest stable version first."""
    current = stable_version(tag)
    if current is None:
        return []
    candidates = [release for release in candidates
                  if stable_version(release['tag']) is not None and stable_version(release['tag']) < current]
    smallest = dict(current_sizes)
    retained = []
    for release in sorted(candidates, key=lambda item: stable_version(item['tag']), reverse=True):
        images = {}
        for name, image in release['images'].items():
            target = image_target(name, release['tag'])
            if (not target or not isinstance(image, dict) or type(image.get('size')) is not int or
                    not 352 <= image['size'] <= 0xffffffff):
                raise ValueError(f'Invalid historical image: {name}')
            pair = target.groups()
            if image['size'] < smallest.get(pair, 0x100000000):
                images[name] = image
                smallest[pair] = image['size']
        if images:
            retained.append({'tag': release['tag'], 'notes': release['notes'], 'images': images})
    return retained


def collect_history(tag, pages, current_sizes):
    """Use only the live release inventory, never old manifests or binary downloads."""
    current = stable_version(tag)
    if current is None:
        return {'tag': tag, 'releases': []}
    candidates = []
    for page in pages:
        for release in page:
            version = stable_version(release['tag_name'])
            if release['draft'] or release['prerelease'] or version is None or version >= current:
                continue
            assets = {asset['name']: asset for asset in release['assets']}
            images = {}
            for name, asset in assets.items():
                if not image_target(name, release['tag_name']):
                    continue
                signature = assets.get(name + '.sig')
                if signature is None or signature['size'] != 64:
                    continue  # Existing unsigned releases cannot be installed over OTA.
                url = signature['url']
                if not re.fullmatch(r'https://api\.github\.com/repos/[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+/releases/assets/[0-9]+', url):
                    raise ValueError(f'Invalid GitHub signature asset URL for {name}')
                images[name] = {'size': asset['size'], 'signature_url': url}
            candidates.append({'tag': release['tag_name'], 'notes': (release['body'] or '')[:255], 'images': images})
    retained = retain_releases(tag, current_sizes, candidates)
    for release in retained:
        for name, image in release['images'].items():
            # An argument vector, never shell source: release text and asset names are untrusted data.
            signature = subprocess.run(['gh', 'api', image.pop('signature_url'),
                                        '-H', 'Accept: application/octet-stream'],
                                       check=True, capture_output=True).stdout
            if len(signature) != 64:
                raise ValueError(f'Expected a 64-byte detached signature for {name}')
            image['signature'] = signature.hex()
    return {'tag': tag, 'releases': retained}


def build_images():
    config = configparser.ConfigParser(interpolation=None)
    config.read('platformio.ini')
    images = {}
    for section in config.sections():
        if not section.startswith('env:'):
            continue
        image = Path('.pio/build') / section.removeprefix('env:') / 'firmware.bin'
        # Match the same 64-byte field that the running firmware checks at OTA time.
        with image.open('rb') as stream:
            stream.seek(0x120)
            target = stream.read(64)
        match = re.fullmatch(rb'BrewPilot image: machine=([a-z0-9-]+) pcb=(\d+(?:\.\d+)+)\x00+', target)
        if len(target) != 64 or not match:
            raise ValueError(f'Invalid OTA target in {image}')
        pair = tuple(value.decode('ascii') for value in match.groups())
        if pair in images:
            raise ValueError(f'Duplicate OTA target: {pair}')
        images[pair] = image

    # Every machine must exist for every PCB revision; both lists come from the images themselves.
    machines = {machine for machine, _ in images}
    revisions = {pcb for _, pcb in images}
    missing = set(product(machines, revisions)) - images.keys()
    if not images or missing:
        raise ValueError(f'Incomplete firmware build, missing targets: {missing}')
    return images


def package(tag, output, notes, history=None):
    if not re.fullmatch(r'fw-v\d+\.\d+\.\d+(?:-[A-Za-z0-9.-]+)?', tag):
        raise ValueError(f'Expected a firmware release tag, got {tag}')
    images = build_images()
    key = signer.find_key()
    if key is None:
        raise ValueError(f'Cannot sign the release: no signing key ({signer.KEY_VARIABLE} or {signer.KEY_FILE})')
    output.mkdir(parents=True, exist_ok=True)
    manifest = {'tag': tag, 'notes': notes[:255], 'images': {}}  # The firmware shows at most 255 bytes.
    for (machine, pcb), image in images.items():
        packaged = output / f'BrewPilot-{machine}-pcb-{pcb}-{tag}.bin'
        shutil.copyfile(image, packaged)
        signer.sign_images([packaged], key, root=Path('.'))
        manifest['images'][packaged.name] = {'size': packaged.stat().st_size,
                                             'signature': Path(f'{packaged}.sig').read_bytes().hex()}
    if history is not None:
        collected = json.loads(history.read_text(encoding='utf-8'))
        if collected['tag'] != tag or not isinstance(collected['releases'], list):
            raise ValueError('Invalid collected release history')
        for release in collected['releases']:
            for image in release['images'].values():
                if not re.fullmatch(r'[0-9a-f]{128}', image.get('signature', '')):
                    raise ValueError('Invalid collected release signature')
        retained = retain_releases(tag, {pair: image.stat().st_size for pair, image in images.items()}, collected['releases'])
        if retained:
            manifest['releases'] = retained
    text = json.dumps(manifest, ensure_ascii=False, separators=(',', ':'))
    if len(text.encode()) > 8 * 1024:  # maxManifestBytes in src/ota/Manifest.h
        raise ValueError('The firmware cannot read a manifest above 8 KiB')
    (output / 'firmware.json').write_text(text, encoding='utf-8')


def release_path(argument):
    path = Path(argument).resolve()
    roots = [Path.cwd()]
    if os.environ.get('RUNNER_TEMP'):
        roots.append(Path(os.environ['RUNNER_TEMP']).resolve())
    for root in roots:
        if path.is_relative_to(root):
            relative = path.relative_to(root).as_posix()
            match = re.fullmatch(r'(?:[\w-][\w.-]*/)*[\w-][\w.-]*', relative)
            if match:
                return root / match.group()
    raise ValueError(f'Invalid release path: {argument}')


if __name__ == '__main__':
    try:
        if sys.argv[1] == '--collect-history':
            sizes = {pair: image.stat().st_size for pair, image in build_images().items()}
            pages = json.loads(release_path(sys.argv[3]).read_text(encoding='utf-8'))
            history = collect_history(sys.argv[2], pages, sizes)
            release_path(sys.argv[4]).write_text(json.dumps(history, ensure_ascii=False, separators=(',', ':')), encoding='utf-8')
        else:
            package(sys.argv[1], release_path(sys.argv[2]), os.environ.get('RELEASE_NOTES', ''),
                    release_path(sys.argv[3]) if len(sys.argv) > 3 else None)
    except (ValueError, signer.SigningError, subprocess.CalledProcessError) as error:
        sys.exit(f'Error: {error}')
