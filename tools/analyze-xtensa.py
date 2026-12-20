"""Replay PlatformIO's firmware compilations without linking or signing an image."""

import json
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys
from tempfile import TemporaryDirectory


# Pinned Xtensa GCC loses track of vector bounds, unique_ptr and initializer_list.
# Keep the traces visible and allow each diagnostic only at its known location.
baseline = {
    'src/ble/scales/acaia.cpp': [
        ('src/ble/scales/acaia.cpp:109:56', 'null-dereference'),
        ('src/ble/scales/acaia.cpp:301:29', 'null-dereference'),
    ],
    'src/ble/scales/bookoo.cpp': [
        ('src/ble/scales/bookoo.cpp:122:9', 'use-of-uninitialized-value'),
    ],
    'src/storage/ShotHistory.cpp': [('src/ble/Shots.h:84:20', 'out-of-bounds')],
    # These three diagnostics have no source location.
    'src/network/Network.cpp': [('cc1plus', 'use-of-uninitialized-value')] * 3,
}


def analyze(entry, output):
    source = entry['file']
    print(f'Analyzing {source}', flush=True)
    command = shlex.split(entry['command'])
    command[command.index('-o') + 1] = str(output)
    command.extend(['-fanalyzer', '-fdiagnostics-plain-output'])
    allowed = baseline.get(source, []).copy()
    command.extend(f'-Wno-error=analyzer-{check}' for _, check in allowed)
    result = subprocess.run(command, cwd=entry['directory'], stderr=subprocess.PIPE, text=True)
    sys.stderr.write(result.stderr)
    passed = result.returncode == 0
    for line in result.stderr.splitlines():
        warning = re.fullmatch(r'(.+?): warning: (.*) \[-Wanalyzer-([\w-]+)\]', line)
        if not warning:
            continue
        location, message, check = warning.groups()
        if (location, check) in allowed and (location != 'cc1plus' or "'<unknown>'" in message):
            allowed.remove((location, check))
        else:
            print(f'Unexpected analyzer warning in {source}: {line}', file=sys.stderr)
            passed = False
    return passed


def main(machine):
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
    sys.exit(main(sys.argv[1]))
