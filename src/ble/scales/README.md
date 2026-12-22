# RemoteScales in BrewPilot

This directory contains the core and Acaia, Bookoo and Felicita drivers from
[Zer0-bit/esp-arduino-ble-scales](https://github.com/Zer0-bit/esp-arduino-ble-scales/tree/ee17c40049c5af2835d2cc9f359da16a1e2439e3)
under the [MIT license](LICENSE). It is a local copy with changes.

[`ScaleClient.cpp`](../ScaleClient.cpp) owns discovery and runs synchronous connection,
service discovery and cleanup on a separate FreeRTOS task. The machine loop
requests a mode or tare and drains up to 16 samples per tick without waiting.
It checks the range of fresh readings after the latest gap and reports the gap
separately. Overflow invalidates the batch. Ordinary open weight shots can use
the new readings without a new tare; opening and learning still require an
uninterrupted session.

Keep these differences when updating upstream:

- Release drivers through a virtual destructor. Handle client exhaustion, limit
  connection attempts to four seconds and retain closing drivers until NimBLE
  releases the handle. Ignore late reports while scanning for the next device.
- Publish only measured weights, including repeated values and real zeroes.
- Return the NimBLE write result from `tare()` on all three drivers. Tare only
  with writes without response. The Arc fails the tare when it cannot. A
  successful write does not confirm zero; only subsequent weight reports carry
  the requested tare ID.
- Subscribe before the Acaia handshake and validate legacy and framed packets.
  Require a gram status before accepting readings. Other units invalidate the stream.
- Decode 24-bit Acaia weights. After a checksum failure drop only the two
  header bytes and resync.
- Read Bookoo FF11 without issuing tare or heartbeat commands on system packets.
  Ignore its unit byte. The weight bytes are always grams.
- Validate the Arc header, digits and packet length. A unit other than grams
  invalidates the stream. Wake the explicitly assigned Arc even if it advertises no name.
- The scanner, factory, plugin registry, LRU cache, logging, timer commands and
  reconnect branches are removed. `ScaleClient.cpp` scans only when an identity
  is assigned or a client searches. The address bytes and type must both match; the assignment
  specifies the driver. Advertised names only identify scales and their driver
  in an explicit search, which lists them for the user to assign.
  The scale must present a stable address to NimBLE across reconnects.

Compare against the pinned source before updating. Run `tools/test-firmware.sh`
and `tools/build-firmware.sh` from the project root, then check reconnects and
machine loop timing with the app and physical scales connected.
