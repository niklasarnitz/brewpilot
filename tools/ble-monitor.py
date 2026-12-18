#!/usr/bin/env -S uv run --script
# /// script
# dependencies = ["bleak>=1,<3"]
# ///
"""Follow live BrewPilot logs until Ctrl+C, reconnecting after a reset."""
import asyncio
import re
import sys

from bleak import BleakClient, BleakScanner
from bleak.exc import BleakError

SERVICE = "6e400001-b5a3-f393-e0a9-e50e24dcca9e"
TX = "6e400003-b5a3-f393-e0a9-e50e24dcca9e"


def show_log(_, data):
    sys.stdout.buffer.write(data)
    sys.stdout.buffer.flush()


async def monitor():
    while True:
        print("Looking for BrewPilot… (Ctrl+C to stop)", flush=True)
        try:
            device = await BleakScanner.find_device_by_filter(
                lambda _, ad: bool(re.fullmatch(r"BrewPilot(?: S27|-(?:S27|M29)-[0-9A-F]{12})", ad.local_name or "")),
                service_uuids=[SERVICE], timeout=30
            )
            if device is None:
                continue
            disconnected = asyncio.Event()
            async with BleakClient(device, disconnected_callback=lambda _, event=disconnected: event.set()) as client:
                await client.start_notify(TX, show_log)
                print(f"Connected to {device.name}. Listening for logs…", flush=True)
                await disconnected.wait()
            print("\nDisconnected.", flush=True)
        except asyncio.TimeoutError:
            print("Bluetooth connection timed out.", file=sys.stderr)
        except (BleakError, OSError) as error:
            print(f"Bluetooth: {error}", file=sys.stderr)
        await asyncio.sleep(2)


if __name__ == "__main__":
    try:
        asyncio.run(monitor())
    except KeyboardInterrupt:
        pass
