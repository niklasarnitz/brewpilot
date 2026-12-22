# PlatformIO pre-script: stamps the firmware with `git describe`, such as v1.2.0 on tag fw-v1.2.0.
# Plain v* tags such as v0.3 mark PCB revisions and are ignored.
import json
import subprocess
from pathlib import Path

Import("env")  # noqa: F821 - provided by PlatformIO

try:
    version = subprocess.run(
        ["git", "describe", "--tags", "--match", "fw-v*", "--always", "--dirty"],
        cwd=env.subst("$PROJECT_DIR"),  # noqa: F821
        capture_output=True, text=True, check=True,
    ).stdout.strip().removeprefix("fw-")
except (OSError, subprocess.CalledProcessError):
    version = "unknown"

# Only Health.cpp includes this header so a new stamp recompiles one object.
build_dir = Path(env.subst("$BUILD_DIR"))  # noqa: F821
build_dir.mkdir(parents=True, exist_ok=True)
header = build_dir / "BrewPilotFirmwareVersion.h"
stamp = f"#pragma once\n#define BREWPILOT_FIRMWARE_VERSION {json.dumps(version, ensure_ascii=False)}\n".encode()
if not header.exists() or header.read_bytes() != stamp:
    header.write_bytes(stamp)
env.AppendUnique(CPPPATH=[str(build_dir)])  # noqa: F821
