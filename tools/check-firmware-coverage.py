"""Fail on uncovered firmware, allowing only paths impossible in this build."""

import argparse
import json
import os
import sys
from pathlib import Path

parser = argparse.ArgumentParser(description=__doc__)
models = ('RANCILIO_S27', 'LA_CIMBALI_M29_SELECT')
parser.add_argument('machine', choices=models)
args = parser.parse_args()
src = Path(__file__).resolve().parents[1] / 'src'
data = json.load(sys.stdin)['data'][0]

# Require the executable headers even when a test binary is accidentally dropped.
sources = {p.relative_to(src) for p in src.rglob('*')
           if p.suffix in {'.h', '.hpp', '.cpp', '.c', '.cc', '.ino'} and p.resolve().is_relative_to(src)}
protocol = {Path('ble') / name for name in ('Backflush.h', 'Doses.h', 'FirmwareUpdateSession.h', 'Scale.h', 'Shots.h', 'Telemetry.h')}
protocol.update(map(Path, ('network/HomeAssistant.h', 'network/Settings.h', 'ble/scales/remote_scales.h')))
headers = {p for p in sources if p.suffix in {'.h', '.hpp'}} - protocol

# Match LLVM's checkout aliases, but only use paths from the local source inventory for reads.
source_paths = {str(src / path): path for path in sources}
files = {}
for record in data['files']:
    path = source_paths.get(os.path.realpath(record['filename']))
    if path is None:
        raise SystemExit('Unexpected source in coverage report')
    files[path] = record
functions = {}
for fn in data['functions']:
    path = source_paths.get(os.path.realpath(fn['filenames'][0]))
    if path is not None:
        functions.setdefault(path, []).append(fn)

inactive = ('LaCimbaliM29ButtonMatrixHandler.cpp' if args.machine == models[0]
            else 'RancilioS27ButtonMatrixHandler.cpp')
unused = {Path('input/matrix') / inactive}
if args.machine == models[0]:
    unused.add(Path('utils/noop.cpp'))  # Only the M29 scanner needs settling time.
else:
    unused.add(Path('output/LedActor.cpp'))  # Only the S27 drives panel LEDs.
expected = sources - headers - unused
failures = [f'Missing coverage: {p}' for p in sorted(expected - files.keys())]
failures.extend(f'{p}: executable code in a header; move it to a .cpp file' for p in sorted(headers & files.keys())
                if files[p]['summary']['functions']['count'])

for path in sorted(sources):
    if path not in files:
        continue
    file = files[path]
    if path in unused:
        print(f'INACTIVE: {path}')
        continue
    name = path.name
    source = (src / path).read_text().splitlines()
    allowed = {'lines': 0, 'functions': 0, 'regions': 0, 'branches': 0}
    # LLVM combines template instantiations for source coverage. Individual
    # instantiations can miss a path another adapter exercises at the same site.
    if all(file['summary'][metric]['count'] == file['summary'][metric]['covered'] for metric in allowed):
        if path in expected and not file['summary']['functions']['count']:
            failures.append(f'{path}: no functions instrumented')
        continue
    for fn in functions.get(path, []):
        for start, _, end, _, count, _, _, kind in fn['regions']:
            if kind != 0 or count:
                continue
            line = source[start - 1].strip()
            failures.append(f'{path}:{start}-{end}: uncovered region: {line}')
    for start, _, _, _, yes, no, *_ in file['branches']:
        if yes and no:
            continue
        line = source[start - 1].strip()
        # LLVM versions swap the two counters for synthetic switch defaults.
        if max(yes, no) and (name, line) in {
                ('BoilerStateHandler.cpp', 'switch (internalState)'),
                ('PreferenceHelper.cpp', 'switch (key)'),
                ('VolumetricsHelper.cpp', 'switch (event)'),
        }:
            allowed['branches'] += (yes == 0) + (no == 0)
            print(f'UNREACHABLE (not covered): {path}:{start} {line}')
        else:
            failures.append(f'{path}:{start}: uncovered branch: {line}')
    for metric, budget in allowed.items():
        counts = file['summary'][metric]
        if counts['count'] - counts['covered'] > budget:
            failures.append(f'{path}: {metric} {counts["covered"]}/{counts["count"]} ({budget} unreachable)')

if failures:
    raise SystemExit('\n'.join(failures))
print('PASS: all reachable firmware lines, functions, regions and branches; see raw LLVM counts above')
