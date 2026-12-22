"""Analyze firmware against the same host adapters as test-firmware.sh."""

import argparse
import os
from pathlib import Path
import shutil
import subprocess
from tempfile import TemporaryDirectory


parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('check', choices=['tidy', 'tsan'])
parser.add_argument('machine', choices=['RANCILIO_S27', 'LA_CIMBALI_M29_SELECT'])
args = parser.parse_args()
os.chdir(Path(__file__).resolve().parents[1])

machine_flag = ('-DBREWPILOT_MACHINE_RANCILIO_S27' if args.machine == 'RANCILIO_S27'
                else '-DBREWPILOT_MACHINE_LA_CIMBALI_M29_SELECT')
profile = [machine_flag, '-DBREWPILOT_PCB_REV="9.8"',
           '-DBREWPILOT_FIRMWARE_VERSION="v7.6.5-test"']
core = sorted(path for folder in ('drivers', 'input', 'output', 'state', 'storage', 'utils')
              for path in Path('src', folder).rglob('*.cpp'))
scales = ['src/ble/ScaleClient.cpp', *sorted(Path('src/ble/scales').glob('*.cpp'))]
scale_flags = ['-std=c++20', '-pthread', '-fno-rtti', '-Wno-unused-parameter',
               '-Wno-unused-private-field', '-DARDUINO', '-Itests/scale', '-Isrc']

if args.check == 'tidy':
    tidy = [os.environ.get('CLANG_TIDY', 'clang-tidy'), '--warnings-as-errors=*',
            '--header-filter=(^|/)src/', '--checks=-*,clang-analyzer-*,concurrency-*,'
            'bugprone-use-after-move,bugprone-infinite-loop,bugprone-sizeof-expression,'
            'bugprone-suspicious-memset-usage']
    flags = ['-std=c++20', *profile, '-Itests/firmware', '-Isrc']
    prefix = os.environ.get('MBEDTLS_PREFIX')
    if not prefix and not Path('/usr/include/mbedtls/ecdsa.h').exists() and shutil.which('brew'):
        prefix = subprocess.check_output(['brew', '--prefix', 'mbedtls@3'], text=True).strip()
    mbedtls = ['-isystem', Path(prefix, 'include')] if prefix else []
    groups = [
        [*sorted(Path('src').glob('*.cpp')), *core, *sorted(Path('src/protocol').glob('*.cpp')), '--', *flags],
        [*scales, '--', *scale_flags],
        ['src/network/Network.cpp', 'src/network/HomeAssistantDetails.cpp', '--', '-Itests/network', '-Itests/ota',
         '-idirafter', 'tests/ble', *flags],
        ['src/network/Lan.cpp', 'src/network/LanCommands.cpp', '--', '-Itests/lan', *mbedtls, *flags],
        ['src/ota/Signature.cpp', 'src/ota/FirmwareUpdate.cpp', 'src/ota/HttpsGet.cpp', '--',
         '-Itests/ota', *mbedtls, *flags],
    ]
    # Clang 18 loses track of va_start in Log.cpp when Health.cpp runs in the same process.
    results = []
    for group in groups:
        separator = group.index('--')
        for source in group[:separator]:
            results.append(subprocess.run([*tidy, source, *group[separator:]]).returncode)
    raise SystemExit(1 if any(results) else 0)
else:
    compiler = [os.environ.get('CXX', 'clang++'), '-Wall', '-Wextra', '-Werror',
                '-fsanitize=thread', '-fno-sanitize-recover=all']
    with TemporaryDirectory() as tmp:
        packets = Path(tmp, 'scale_packets')
        subprocess.run([*compiler, *scale_flags, *scales, 'tests/scale_packets.cpp',
                        '-o', packets], check=True)
        subprocess.run([packets], check=True, timeout=60)
        concurrency = Path(tmp, 'firmware_concurrency')
        subprocess.run([*compiler, '-std=c++20', '-pthread', *profile, '-Itests/firmware',
                        '-Isrc', 'src/state/FlowMeter.cpp', 'tests/firmware_concurrency.cpp', '-o', concurrency], check=True)
        subprocess.run([concurrency], check=True, timeout=60)
