"""Package the OTA application from each PlatformIO environment, never the merged flash image."""

import configparser
from itertools import product
from pathlib import Path
import re
import shutil
import sys


def package(tag, output):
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
    output.mkdir(parents=True, exist_ok=True)
    for (machine, pcb), image in images.items():
        shutil.copyfile(image, output / f'BrewPilot-{machine}-pcb-{pcb}-{tag}.bin')


if __name__ == '__main__':
    package(sys.argv[1], Path(sys.argv[2]))
