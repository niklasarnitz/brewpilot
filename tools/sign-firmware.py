#!/usr/bin/env python3
"""Sign firmware images for the update over Bluetooth.

Usage: sign-firmware.py [--require-key] IMAGE.bin...

Writes IMAGE.bin.sig next to each image: an ECDSA P-256 signature over the SHA-256 of the whole image, as 64 raw
bytes (r, then s). The firmware accepts an update only with this signature (src/ble/FirmwareUpdate.cpp).

The private key is a PEM, taken from the environment variable FIRMWARE_SIGNING_KEY (the PEM text, as in the
GitHub secret) or, when that is unset or empty, from ~/.brewpilot-keys/firmware-signing-key.pem. Without a key
the images stay unsigned: the tool says so and removes an old .sig, unless --require-key makes that an error.
The tool refuses a key whose public half is not the one compiled into the firmware (src/ble/FirmwareSigningKey.h).
The key is never printed or written anywhere.

Needs the openssl command (LibreSSL from macOS works too).
"""
import os
import re
import subprocess
import sys
from pathlib import Path

KEY_VARIABLE = "FIRMWARE_SIGNING_KEY"
KEY_FILE = Path.home() / ".brewpilot-keys" / "firmware-signing-key.pem"
KEY_HEADER = Path("src/ble/FirmwareSigningKey.h")
ROOT = Path(__file__).resolve().parents[1]


class SigningError(Exception):
    pass


def find_key():
    """The private key PEM, or None when this machine has none."""
    text = os.environ.get(KEY_VARIABLE, "").strip()
    if text:
        return text + "\n"
    try:
        return KEY_FILE.read_text()
    except OSError:
        return None


def openssl(*arguments, key=None, what):
    """Runs openssl with the key on stdin, so it never touches the disk or the command line."""
    try:
        done = subprocess.run(["openssl", *arguments], input=key.encode() if key else None,
                              capture_output=True)
    except OSError as error:
        raise SigningError(f"Cannot run openssl: {error}") from error
    if done.returncode:
        raise SigningError(f"openssl could not {what}; is the signing key an EC P-256 private key in PEM format?")
    return done.stdout


def der_integers(der):
    """r and s from a DER ECDSA-Sig-Value: SEQUENCE { INTEGER r, INTEGER s }."""
    def header(offset, tag):
        if der[offset] != tag:
            raise SigningError("Unexpected signature format from openssl")
        length = der[offset + 1]
        offset += 2
        if length & 0x80:
            count = length & 0x7F
            length = int.from_bytes(der[offset:offset + count], "big")
            offset += count
        return offset, length

    offset, length = header(0, 0x30)
    if offset + length != len(der):
        raise SigningError("Unexpected signature format from openssl")
    values = []
    for _ in range(2):
        offset, length = header(offset, 0x02)
        values.append(int.from_bytes(der[offset:offset + length], "big"))
        offset += length
    return values


def sign(image_path, key):
    """The 64-byte signature of the image file."""
    der = openssl("dgst", "-sha256", "-sign", "/dev/stdin", str(image_path), key=key, what="sign the image")
    r, s = der_integers(der)
    if not (0 < r < 1 << 256 and 0 < s < 1 << 256):
        raise SigningError("Unexpected signature value from openssl")
    return r.to_bytes(32, "big") + s.to_bytes(32, "big")


def public_key(key):
    """The key's public point as the firmware stores it: 0x04, X, Y."""
    der = openssl("pkey", "-in", "/dev/stdin", "-pubout", "-outform", "DER", key=key, what="read the key")
    point = der[-65:]
    if len(point) != 65 or point[0] != 4:
        raise SigningError("The key is not an EC P-256 key")
    return point


def firmware_public_key(root=ROOT):
    """The public key compiled into the firmware under root."""
    text = (Path(root) / KEY_HEADER).read_text()
    initializer = re.search(r"signingKey\[65\]\s*=\s*\{([^}]*)\}", text)
    point = bytes(int(value, 16) for value in re.findall(r"0x([0-9a-fA-F]{2})", initializer.group(1))) \
        if initializer else b""
    if len(point) != 65:
        raise SigningError(f"Cannot read the public key from {KEY_HEADER}")
    return point


def sign_images(images, key, root=ROOT):
    """Writes IMAGE.sig for every image; root is the project with src/ble/FirmwareSigningKey.h."""
    if public_key(key) != firmware_public_key(root):
        raise SigningError(f"The signing key does not belong to the public key in {KEY_HEADER}; "
                           "the firmware would refuse these images.")
    for image in map(Path, images):
        signature = sign(image, key)
        sig = image.with_name(image.name + ".sig")
        sig.write_bytes(signature)
        print(f"Signed {image.name} -> {sig.name}")


def sign_or_report(images, require_key=False, root=ROOT):
    """Signs when a key exists; otherwise reports the images as unsigned (an error with require_key)."""
    key = find_key()
    if key is not None:
        sign_images(images, key, root)
        return True
    for image in map(Path, images):
        image.with_name(image.name + ".sig").unlink(missing_ok=True)  # Never leave a signature of an older build.
    message = (f"{', '.join(Path(i).name for i in images)} NOT signed: no signing key "
               f"({KEY_VARIABLE} or {KEY_FILE}). The firmware refuses unsigned updates; flash such a build over USB.")
    if require_key:
        raise SigningError(message)
    print(f"UNSIGNED: {message}")
    return False


if __name__ == "__main__":
    arguments = sys.argv[1:]
    required = arguments[:1] == ["--require-key"]
    images = arguments[required:]
    if not images or any(argument.startswith("-") for argument in images):
        sys.exit(__doc__)
    try:
        sign_or_report(images, required)
    except (SigningError, OSError) as error:
        sys.exit(f"Error: {error}")
