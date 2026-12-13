#!/usr/bin/env -S uv run --script
# /// script
# dependencies = ["bleak>=1,<3"]
# ///
"""Install a firmware image on one BrewPilot over BLE.

Usage: ota-upload.py                         list BrewPilots in range
       ota-upload.py firmware.bin ADDRESS    install on the BrewPilot with this address
"""
import asyncio
import hashlib
import re
import struct
import sys

from bleak import BleakClient, BleakScanner

SERVICE = "6e400001-b5a3-f393-e0a9-e50e24dcca9e"
CONTROL = "6e400008-b5a3-f393-e0a9-e50e24dcca9e"
DATA = "6e400009-b5a3-f393-e0a9-e50e24dcca9e"
NAME = re.compile(r"BrewPilot-(?:S27|M29)-[0-9A-F]{12}")
PHASES = ["idle", "waiting", "receiving", "restarting"]
RESULTS = ["none", "machine not settled (boiler full, nothing running?)", "bad request", "image too large",
           "timeout", "disconnected", "aborted", "flash error", "image is for another machine or PCB revision",
           "checksum mismatch", "installed"]
STEP = 4096
STATUS_WAIT = 5  # well below the board's 30 s stall timeout


def decode(data):
    _, phase, result, _, received, _ = struct.unpack("<BBBBII", bytes(data))
    return PHASES[phase], RESULTS[result], received


async def list_boards():
    found = await BleakScanner.discover(timeout=10, return_adv=True, service_uuids=[SERVICE])
    boards = [(d.address, ad.local_name) for d, ad in found.values() if NAME.fullmatch(ad.local_name or "")]
    if not boards:
        sys.exit("No BrewPilot found.")
    for address, name in boards:
        print(f"{address}  {name}")


async def upload(path, address):
    image = open(path, "rb").read()
    device = await BleakScanner.find_device_by_address(address, timeout=30)
    if device is None or not NAME.fullmatch(device.name or ""):
        sys.exit(f"No BrewPilot with address {address} found.")
    statuses = asyncio.Queue()
    async with BleakClient(device) as client:
        await client.start_notify(CONTROL, lambda _, data: statuses.put_nowait(decode(data)))

        async def next_status():
            # A missed notification is recovered by reading the status, which is also readable.
            try:
                status = await asyncio.wait_for(statuses.get(), STATUS_WAIT)
            except asyncio.TimeoutError:
                status = decode(await client.read_gatt_char(CONTROL))
            phase, result, received = status
            if phase == "idle":
                sys.exit(f"\nUpdate ended: {result}")
            return phase, result, received

        print(f"Connected to {device.name}; requesting update mode for {len(image)} bytes…")
        await client.write_gatt_char(CONTROL, bytes([1]) + struct.pack("<I", len(image)) +
                                     hashlib.md5(image).digest(), response=True)
        phase = "waiting"
        while phase == "waiting":
            phase, result, _ = await next_status()
        chunk = min(508, client.mtu_size - 3 - 4)
        offset = 0
        while phase == "receiving":
            end = min(len(image), (offset // STEP + 1) * STEP)
            while offset < end:
                payload = image[offset:min(end, offset + chunk)]
                await client.write_gatt_char(DATA, struct.pack("<I", offset) + payload, response=False)
                offset += len(payload)
            # The board reports every 4096 bytes and at the end; continue from its offset, which also
            # resends anything it dropped.
            phase, result, received = await next_status()
            while phase == "receiving" and not statuses.empty():
                phase, result, received = await next_status()
            if phase == "receiving":
                offset = received
            print(f"\r{min(offset, len(image)) * 100 // len(image):3d}%", end="", flush=True)
        if phase != "restarting" or result != "installed":
            sys.exit(f"\nUpdate ended in phase {phase}: {result}")
        print("\nInstalled; the machine restarts. The new firmware is kept after 30 s without a crash.")


if __name__ == "__main__":
    if len(sys.argv) == 1:
        asyncio.run(list_boards())
    elif len(sys.argv) == 3:
        asyncio.run(upload(sys.argv[1], sys.argv[2]))
    else:
        sys.exit(__doc__)
