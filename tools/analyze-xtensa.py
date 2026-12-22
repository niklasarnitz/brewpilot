"""Replay PlatformIO's firmware compilations without linking or signing an image."""

import json
import os
from pathlib import Path
import shlex
import subprocess
import sys
from tempfile import TemporaryDirectory


# Pinned Xtensa GCC loses track of vector bounds and unique_ptr.
# Keep the traces visible and allow each diagnostic only at its known location.
baseline = {
    'src/ble/scales/acaia.cpp': [
        ('src/ble/scales/acaia.cpp:109:56', 'null-dereference'),
        ('src/ble/scales/acaia.cpp:301:29', 'null-dereference'),
    ],
    'src/ble/scales/bookoo.cpp': [
        ('src/ble/scales/bookoo.cpp:122:9', 'use-of-uninitialized-value'),
    ],
    # These three diagnostics have no source location.
    'src/network/Network.cpp': [('cc1plus', 'use-of-uninitialized-value')] * 3,
}


def analyze(entry, output):
    source = entry['file']
    print(f'Analyzing {source}', flush=True)
    command = shlex.split(entry['command'])
    command[command.index('-o') + 1] = str(output)
    # LTO defers analysis to the link step, which this compile-only check never runs.
    # Model the ESP32's prebuilt libstdc++: ordinary operator new throws on failure.
    # With -fno-exceptions GCC 14 instead assumes it can return null, even inside vector.
    command.extend(['-fno-lto', '-fexceptions', '-fanalyzer', '-fdiagnostics-plain-output'])
    allowed = baseline.get(source, []).copy()
    command.extend(f'-Wno-error=analyzer-{check}' for _, check in allowed)
    result = subprocess.run(command, cwd=entry['directory'], stderr=subprocess.PIPE, text=True)
    sys.stderr.write(result.stderr)
    passed = result.returncode == 0
    for line in result.stderr.splitlines():
        location, warning, detail = line.partition(': warning: ')
        message, analyzer, suffix = detail.rpartition(' [-Wanalyzer-')
        if not warning or not analyzer:
            continue
        check = suffix.removesuffix(']')
        if (location, check) in allowed and (location != 'cc1plus' or "'<unknown>'" in message):
            allowed.remove((location, check))
        else:
            print(f'Unexpected analyzer warning in {source}: {line}', file=sys.stderr)
            passed = False
    return passed


def main(args):
    if args == ['rancilio-s27']:
        machine = 'rancilio-s27'
    elif args == ['la-cimbali-m29-select']:
        machine = 'la-cimbali-m29-select'
    else:
        sys.exit('Usage: analyze-xtensa.py {rancilio-s27|la-cimbali-m29-select}')
    os.chdir(Path(__file__).resolve().parents[1])
    os.environ['LC_ALL'] = 'C'
    database = Path('compile_commands.json')
    previous = database.read_bytes() if database.exists() else None
    try:
        subprocess.run(['pio', 'run', '-e', machine, '-t', 'compiledb'], check=True)
        entries = json.loads(database.read_text())
    finally:
        if previous is None:
            database.unlink(missing_ok=True)
        else:
            database.write_bytes(previous)

    firmware = [entry for entry in entries if entry['file'].startswith('src/')]
    missing = {str(path) for path in Path('src').rglob('*.cpp')} - {e['file'] for e in firmware}
    if not firmware or missing:
        sys.exit(f'Incomplete firmware compilation database: {sorted(missing)}')
    with TemporaryDirectory() as tmp:
        results = [analyze(entry, Path(tmp) / f'{i}.o') for i, entry in enumerate(firmware)]
    return 0 if all(results) else 1


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
