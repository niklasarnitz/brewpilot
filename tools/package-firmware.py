"""Package the OTA application from each PlatformIO environment, never the merged flash image.

Every image is signed (tools/sign-firmware.py) with the key from FIRMWARE_SIGNING_KEY or ~/.brewpilot-keys, so a
release gets one .bin and one .bin.sig per image, plus firmware.json, which tells running machines about all of
them. RELEASE_NOTES supplies its notes. Without a key nothing is packaged."""

import configparser
import importlib.util
import json
import os
from itertools import product
from pathlib import Path
import re
import shutil
import sys

spec = importlib.util.spec_from_file_location('sign_firmware', Path(__file__).with_name('sign-firmware.py'))
signer = importlib.util.module_from_spec(spec)
spec.loader.exec_module(signer)


def package(tag, output, notes):
    if not re.fullmatch(r'fw-v\d+\.\d+\.\d+(?:-[A-Za-z0-9.-]+)?', tag):
        raise ValueError(f'Expected a firmware release tag, got {tag}')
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
    text = json.dumps(manifest, ensure_ascii=False, separators=(',', ':'))
    if len(text.encode()) > 8 * 1024:  # maxManifestBytes in src/ota/Manifest.h
        raise ValueError('The firmware cannot read a manifest above 8 KiB')
    (output / 'firmware.json').write_text(text, encoding='utf-8')


if __name__ == '__main__':
    try:
        package(sys.argv[1], Path(sys.argv[2]), os.environ.get('RELEASE_NOTES', ''))
    except (ValueError, signer.SigningError) as error:
        sys.exit(f'Error: {error}')
