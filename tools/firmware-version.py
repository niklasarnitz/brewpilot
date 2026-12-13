# PlatformIO pre-script: stamps the firmware with `git describe`, such as v1.2.0 on tag fw-v1.2.0.
# Plain v* tags such as v0.3 mark PCB revisions and are ignored.
import subprocess

Import("env")  # noqa: F821 - provided by PlatformIO

try:
    version = subprocess.run(
        ["git", "describe", "--tags", "--match", "fw-v*", "--always", "--dirty"],
        cwd=env.subst("$PROJECT_DIR"),  # noqa: F821
        capture_output=True, text=True, check=True,
    ).stdout.strip().removeprefix("fw-")
except (OSError, subprocess.CalledProcessError):
    version = "unknown"

env.Append(CPPDEFINES=[("BREWPILOT_FIRMWARE_VERSION", env.StringifyMacro(version))])  # noqa: F821
