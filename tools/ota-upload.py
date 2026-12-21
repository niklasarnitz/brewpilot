#!/usr/bin/env -S uv run --script
# /// script
# dependencies = ["bleak>=1,<3"]
# ///
"""Install a firmware image on one BrewPilot over BLE.

Usage: ota-upload.py                         list BrewPilots in range
       ota-upload.py firmware.bin ADDRESS    install on the BrewPilot with this address

Run from a directory containing both files, directly or in a subdirectory.
The firmware accepts only a signed image. The signature is the file next to the image with .sig added
(firmware.bin.sig, 64 bytes); every build writes it when a signing key is available (tools/sign-firmware.py).
"""
import asyncio
import re
import struct
import sys
from pathlib import Path

from bleak import BleakClient, BleakScanner
from bleak.exc import BleakError

SERVICE = "6e400001-b5a3-f393-e0a9-e50e24dcca9e"
CONTROL = "6e400008-b5a3-f393-e0a9-e50e24dcca9e"
DATA = "6e400009-b5a3-f393-e0a9-e50e24dcca9e"
NAME = re.compile(r"BrewPilot-(?:S27|M29)-[0-9A-F]{12}")
PHASES = ["idle", "waiting", "receiving", "restarting"]
RESULTS = ["none", "machine not settled (boiler full, nothing running?)",
           "bad request (a firmware older than BLE protocol 2 takes no signed update: use the BrewPilot app or flash it over USB)",
           "image too large",
           "timeout", "disconnected", "aborted", "flash error", "image is for another machine or PCB revision",
           "checksum mismatch", "installed", "bad signature (the image is not signed by the BrewPilot firmware key)"]
SIGNATURE_SIZE = 64
MAX_WINDOW_BYTES = 8192
MAX_WINDOW_PACKETS = 48
IO_TIMEOUT = 10  # Below the board's 30 s stall timeout.


def decode(data, size, sent):
    if len(data) != 12:
        raise ValueError("Invalid update status length")
    version, phase, result, reserved, received, total = struct.unpack("<BBBBII", data)
    if version != 1 or reserved or phase >= len(PHASES) or result >= len(RESULTS):
        raise ValueError("Invalid update status")
    if phase == 0:
        raise ValueError(f"Update ended: {RESULTS[result]}")
    if total != size or received > sent:
        raise ValueError("Unexpected firmware size or offset")
    if phase == 3:
        if result != 10 or received != size:
            raise ValueError("Installation not confirmed")
    elif result or received == size or (phase == 1 and (sent or received)):
        raise ValueError("Invalid update progress")
    return PHASES[phase], received


async def list_boards():
    found = await BleakScanner.discover(timeout=10, return_adv=True, service_uuids=[SERVICE])
    boards = [(d.address, ad.local_name) for d, ad in found.values() if NAME.fullmatch(ad.local_name or "")]
    if not boards:
        sys.exit("No BrewPilot found.")
    for address, name in boards:
        print(f"{address}  {name}")


async def send_window(client, image, offset, chunk):
    # Keep payloads full until EOF, including when resuming from a partial acknowledgement.
    end = min(len(image), offset + min(MAX_WINDOW_PACKETS, MAX_WINDOW_BYTES // chunk) * chunk)
    while offset < end:
        payload = image[offset:min(end, offset + chunk)]
        packet = struct.pack("<I", offset) + payload
        await asyncio.wait_for(client.write_gatt_char(DATA, packet, response=False), IO_TIMEOUT)
        offset += len(payload)
    return end


async def begin_update(client, image, signature):
    mtu = client.mtu_size
    if not isinstance(mtu, int) or mtu < 23:
        raise ValueError("Invalid Bluetooth MTU")
    chunk = min(508, mtu - 3 - 4)
    command = b'\x03' + struct.pack("<I", len(image)) + signature
    await asyncio.wait_for(client.write_gatt_char(CONTROL, command, response=True), IO_TIMEOUT)
    for _ in range(50):
        data = await asyncio.wait_for(client.read_gatt_char(CONTROL), IO_TIMEOUT)
        phase, _ = decode(data, len(image), 0)
        if phase == "receiving":
            return chunk
        await asyncio.sleep(0.1)
    raise ValueError("Machine did not enter update mode")


async def transfer(client, image, signature):
    chunk = await begin_update(client, image, signature)
    confirmed = retries = 0
    while True:
        sent = await send_window(client, image, confirmed, chunk)
        # Read even after the final window: a missed notification can outlast the 1 s reboot delay.
        data = await asyncio.wait_for(client.read_gatt_char(CONTROL), IO_TIMEOUT)
        phase, received = decode(data, len(image), sent)
        if phase == "restarting":
            return
        if received < confirmed:
            raise ValueError("Firmware offset moved backwards")
        if received > confirmed:
            confirmed = received
            retries = 0
            print(f"\r{confirmed * 100 // len(image):3d}%", end="", flush=True)
        else:
            retries += 1
            if retries > 5:
                raise ValueError("Firmware update stalled")


async def upload(image, signature, address):
    # The fixed 64-byte target at 0x120 must fit in the image (FirmwareUpdateSession.h).
    if not 0x160 <= len(image) <= 0xffffffff:
        raise ValueError("Invalid firmware image size")
    device = await BleakScanner.find_device_by_address(address, timeout=30)
    if device is None or not NAME.fullmatch(device.name or ""):
        sys.exit(f"No BrewPilot with address {address} found.")
    async with BleakClient(device) as client:
        print(f"Connected to {device.name}; requesting update mode for {len(image)} bytes…")
        await transfer(client, image, signature)
        print("\r100%\nInstalled; the machine restarts. Leave it on for at least 30 s and until idle with a full boiler and Bluetooth available.")


def local_file(path):
    resolved = path.resolve()
    root = Path.cwd()
    if resolved == root or not resolved.is_relative_to(root):
        sys.exit("The image and signature must be inside the working directory.")
    return resolved


if __name__ == "__main__":
    if len(sys.argv) == 1:
        asyncio.run(list_boards())
    elif len(sys.argv) == 3:
        path = Path(sys.argv[1])
        try:
            image_path = local_file(path)
            signature_path = local_file(path.with_name(path.name + ".sig"))
            image = image_path.read_bytes()
            signature = signature_path.read_bytes()
        except OSError as error:
            sys.exit(f"{error}\nThe firmware accepts only signed images: build with a signing key "
                     "(FIRMWARE_SIGNING_KEY or ~/.brewpilot-keys/firmware-signing-key.pem) so that a .sig is written.")
        if len(signature) != SIGNATURE_SIZE:
            sys.exit(f"{path.name}.sig must be {SIGNATURE_SIZE} bytes, not {len(signature)}.")
        try:
            asyncio.run(upload(image, signature, sys.argv[2]))
        except ValueError as error:
            sys.exit(f"\n{error}")
        except (asyncio.TimeoutError, TimeoutError):  # Distinct before Python 3.11.
            sys.exit("\nBluetooth timed out. Installation not confirmed. Reconnect and check the firmware version.")
        except (BleakError, OSError) as error:
            sys.exit(f"\nInstallation not confirmed. Reconnect and check the firmware version. Bluetooth: {error}")
    else:
        sys.exit(__doc__)
