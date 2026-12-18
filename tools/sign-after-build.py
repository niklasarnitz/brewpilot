# PlatformIO post-script: signs every firmware.bin it builds with tools/sign-firmware.py, so each local and
# release build has a firmware.bin.sig. Without a signing key the build still succeeds and says "UNSIGNED".
import importlib.util
from pathlib import Path

Import("env")  # noqa: F821 - provided by PlatformIO

project = Path(env.subst("$PROJECT_DIR"))  # noqa: F821
spec = importlib.util.spec_from_file_location("sign_firmware", project / "tools" / "sign-firmware.py")
signer = importlib.util.module_from_spec(spec)
spec.loader.exec_module(signer)


def sign(source, target, env):  # noqa: ARG001
    try:
        signer.sign_or_report([env.subst("$BUILD_DIR/${PROGNAME}.bin")], root=project)
    except (signer.SigningError, OSError) as error:
        env.Exit(f"Signing failed: {error}")


env.AddPostAction("$BUILD_DIR/${PROGNAME}.bin", sign)  # noqa: F821
