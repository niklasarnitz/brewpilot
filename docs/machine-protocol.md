# Machine protocol 8

The public BLE Info characteristic (`6E400005-B5A3-F393-E0A9-E50E24DCCA9E`) advertises protocol 8. Its JSON `id` is the factory eFuse MAC in byte order: 12 uppercase hex characters, no separators, with leading zeros preserved:

```json
{"protocol":8,"machine":"rancilio-s27","pcb":"0.3","firmware":"v1.2.0","id":"0001ABCDEF23"}
```

`pcb` is the board revision from `platformio.ini`. `firmware` comes from the last `fw-v` tag, or is the commit. The ID is independent of the advertised name, machine name and phone’s BLE peripheral identifier. The app requires a matching protocol version for everything except the signed Bluetooth firmware update, which it also offers to older firmware from protocol 2 on.

All other machine reads and writes require an encrypted BLE connection. Open pairing remains available without physical confirmation; it is not an ownership or proximity check. Notifications go only to an encrypted subscriber. Read protected telemetry before subscribing to trigger pairing if needed, even if public Info is unavailable. An early CCCD subscription cannot take over a stream from another peer; if a stream already had a subscriber, subscribe again once the link is encrypted.

Pairing uses LE Secure Connections with bonding and no PIN ("Just Works"), and falls back to legacy pairing for phones without it. The machine keeps three bonds and replaces the oldest.

All characteristics belong to the Nordic UART service `6E400001-B5A3-F393-E0A9-E50E24DCCA9E`. The live log arrives as notifications on `6E400003-B5A3-F393-E0A9-E50E24DCCA9E`.

At boot, the firmware queues a Service Changed indication for bonded peers that subscribed to it. The app discovers services and characteristics on each connection. Rediscovery after an update still depends on the phone's Bluetooth cache.

## Status

The encrypted read/notify characteristic `6E400012-B5A3-F393-E0A9-E50E24DCCA9E` sends 20 bytes about every 250 ms. All values are unsigned and little endian.

| Offset | Type | Content |
| --- | --- | --- |
| 0 | u8 | Version 2 |
| 1 | u8 | Bits 0–7: boiler filling, pump requested, hot water running, group 1 dispensing, group 2 dispensing, group 1 installed, group 2 installed, flow meters installed |
| 2, 3 | u8 each | Active key of group 1 and 2: 0 left single, 1 left double, 2 right single, 3 right double, 4 Continuous, 5 Continuous held, 6 backflush (also in pauses), 7 none |
| 4 | u8 | Bits 0–4: being programmed (0 nothing, 1 group 1, 2 group 2, 3 hot water). Bits 5–7: no flow in group 1, no flow in group 2, boiler filling too long |
| 5, 6 | u8 each | Backflush cycle of group 1 and 2: 1–10 including the pause after it, otherwise 0 |
| 7 | u8 | Model: 1 S27, 2 M29 |
| 8, 10 | u16 each | Pulses since the shot started and target, group 1 |
| 12, 14 | u16 each | The same for group 2 |
| 16 | u32 | Seconds since start |

Pulses stop at 65535. Both values are 0 when idle and during a backflush. The target is 0 for Continuous and while learning.

## Commands

Read `6E40000F-B5A3-F393-E0A9-E50E24DCCA9E` to open a command session. The first reply is `Hello`, with a nonzero token and request ID 0. One connection owns the command channel until disconnect, and a second paired client gets a one-byte zero on read. Use a GATT write with response for each complete request. **Read the matching non-pending reply before the next write.** BLE ignores new writes until that read, even if GATT acknowledges them. If polling times out, keep reading or reconnect and re-read state before making another change. Requests larger than MTU minus three need a GATT long write. Prefer MTU 245 or higher so replies fit a single ATT read response. At a smaller MTU the client needs Read Blob support; overlapping command reads from multiple clients are not supported, because NimBLE shares the characteristic value across reads.

Encode all integers little endian. The request header is `u8 version=2, u8 operation, u32 token, u32 request ID`; the reply adds `u8 result` before the payload. Total limits are 172 bytes per request and 244 per reply. Use nonzero increasing request IDs within a session. Results: `0` OK, `1` busy, `2` storage unavailable or save failed, `3` invalid, `4` stale, `5` duplicate, `6` pending. Once a valid header reaches the dispatcher, its ID is consumed even if the payload is invalid or the machine is busy. Re-read the relevant state before retrying any uncertain write, including after reconnect. Disconnect drops unclaimed requests; a request already on the machine task may finish. No operation can dispense water.

| Op | Request payload | OK payload |
| --: | --- | --- |
| 1 Settings | Empty | Opaque dose revision `u32`, mode `u8` (0 volumetric, 1 weight, 2 timed), dose fault `u8` (0 loaded, 2 temporarily unavailable), four targets `u32`, four length-prefixed names, cleaning storage state `u8`, four cleaning values as in op 10, hot water ms `u32`, primary scale present `u8` then its eight identity bytes if present, then per dose what its last Program by Weight shot measured: `u32` amount in pulses or ms, `u16` tenths of a gram, `u32` flow in micrograms per pulse or ms (all zero if not taught by weight) |
| 2 Health | Empty | Length-prefixed firmware, board, model; uptime seconds, boot, free heap, minimum heap, reset reason, loop and max loop µs (`u32` each); RSSI `i16`; storage stats available `u8`, used, free and total NVS entries (`u32` each); probe sampled `u8`, status and raw (`i32` each); two flow tuples `(u64 sample ms, u32 pulses, u32 last edge ms)` |
| 3 Counters | Empty | Reliable `u8`, group 1 then group 2 counters in `usage::Group` order, machine counters in `usage::Machine` order, then two cleaning counts (all counters `u64`). The final `u8` reports cleaning reminders for groups 1 and 2 (bits 0 and 1) and concurrent cleaning/brewing (bit 2). |
| 4 Diagnostics | `u8 kind, u8 index` | Kind 0: event count `u8`, then the selected event if present: stamp, measurement `i32`, code, context, source, severity (`u8` each), length-prefixed firmware. Kind 1: count and active-context mask (`u32` each), first and last stamps. Stamp is three `u32`: boot, uptime seconds, Unix seconds (zero if unavailable). |
| 5 History | `u8 starting slot` (0–19) | `u64 history namespace`, `u8 next slot` (20 ends the scan), `u8 storage fault`, then the non-empty summaries from up to five slots. Each summary is the 30-byte shot record followed by its `u64` durable ID. |
| 6 Live | `u8 group, u64 expected shot ID, u64 next sample index` | `u64 history namespace`, `u64 shot ID, u8 active, u64 first returned index, u64 next available index`, then up to 14 samples `(u64 elapsed ms, u32 pulses, i16 weight tenths)`. |
| 7 Set mode | `u32 dose revision, u8 mode, u8 confirmation=1` | Empty |
| 8 Set targets | `u32 dose revision`, four `u32` targets | Empty |
| 9 Set name | `u8 button` (0–3) then UTF-8 name to the end of the request | Empty |
| 10 Edit cleaning | `u8 field mask, u32 pump ms, u32 pause ms, u32 cycles, u32 reminder interval` | Empty |
| 11 Set scale | Primary identity only (preserve secondary), primary identity + `u8 0` (clear secondary), primary identity + `u8 1` + secondary identity (replace both), or empty (remove both) | Empty |
| 12 Reset counters | `u8 scope, u8 group, u8 counter, u8 confirmation=1` | Empty |
| 13 Clear diagnostics | `u8 confirmation=1` | Empty |
| 15 Set hot water | `u32 milliseconds` | Empty |
| 16 Scales | Empty | `u8 primary present`, primary identity if present, `u8 secondary present`, secondary identity if present. This read remains available when the machine blocks settings changes. |
| 18 Scale activity | Empty | The 18-byte activity frame below |
| 19 Teach | `u8 command, u16 target tenths, u32 owner`: 0 cancel, 1 open, 2 arm, 3 disarm, 4 close | Empty |
| 21 Set secondary scale | M29 only: `u8 0` to clear, or `u8 1` + secondary identity to replace | Empty |
| 22 Search scales | Empty | `u8 count` (0–6), then for each scale its eight identity bytes and length-prefixed advertised name (printable ASCII, at most 20 bytes) |
| 23 Machine name | Empty | Length-prefixed name. Without an own name, the advertised one |
| 24 Set machine name | UTF-8 name to the end of the request. Empty or only spaces for the advertised one | Empty |

Numbers 14, 17 and 20 are retired and return invalid.

Strings carry a `u8` byte length unless stated otherwise. Names are at most 32 UTF-8 bytes and empty clears the name. Targets use pulses, tenths of a gram or milliseconds depending on mode; zero is unset. A confirmed mode change clears targets and corrections while retaining names. Counter scopes 0–4 are one group counter, one machine counter, all counters in a group, one group's cleaning count, and all usage counters excluding cleaning. Unused group and counter fields must be zero. Counter resets and diagnostic clears update RAM and schedule persistence through their existing idle-write policies.

Dose fault 2 means wait and re-read Settings after idle recovery. The opaque dose revision belongs to the session that read it. After reconnecting, fetch Settings again and ask for a new confirmation before submitting a stale edit. Name, cleaning, hot water and scale writes have no revision and use last-writer-wins semantics. Editing a name does not change the mode/target revision.

After an uncertain hot water or scale write, edits to that record return a storage error until idle readback. Hot water reports zero while its duration is uncertain. The same goes for the machine name while it can't be read, and op 23 returns a storage error. A reported scale can still be the previous one, but cannot start a weight dose until verified.

Cleaning state `0` is reliable, including defaults for an absent or dropped `CLEANING` record. Op 10 requires this state. Its nonzero mask selects fields with bits 0–3 in payload order; unselected words are ignored. State `2` means storage is temporarily unavailable, including after an uncertain write. Op 10 cannot save then; wait for idle recovery and read Settings again. The read values are then runtime fallbacks, not confirmed stored values. Cycles are 1–10, pump time is 1–20000 ms, pause is 0–20000 ms, and reminder interval 0 disables reminders.

Diagnostics events (op 4 kind 0) are a mutable index scan. Insertion at capacity or a clear can shift the events between reads without changing the count. The app retries once from index zero if it detects a shift or clear. Matching by stamp and event contents is best effort because identical occurrences have no distinct IDs. History (op 5) also scans a changing ring; rescan from slot zero and deduplicate by durable identity rather than slot.

Each scale identity is six address bytes in NimBLE order, `u8 address type, u8 driver`. Op 11 accepts exactly 0, 8, 9 or 17 bytes as described above. To swap a pair, send both assignments in one 17-byte request; firmware saves the pair atomically. To edit Group 2 alone, use op 21: the machine merges the change with its current primary on the machine task and rejects the edit if no primary is assigned. One assignment is shared across an M29; with two, primary serves group 1 and secondary serves group 2. A shared scale contributes live weight only to the group that owns it. S27 rejects a secondary. Op 22 needs a command session. The first request starts a search with an empty list; each further request returns the scales found so far and keeps the search running for another five seconds. Repeat it about once a second and stop to end the search. Assigned scales are disconnected during a search so that they advertise too, and reconnect when it ends. An assignment or a firmware update ends it early. The search recognizes Acaia, Bookoo and Felicita scales by advertised name and never connects to or assigns one. It returns busy under the same conditions as an assignment. The encrypted BLE read/notify characteristic `6E40000E-B5A3-F393-E0A9-E50E24DCCA9E` and op 18 return the same frame. Op 20 is invalid and stays unused.

| Offset | Field |
| ---: | --- |
| 0 | Frame version `3` |
| 1 | Teaching: idle, armed, running, saving, saved, failed (`0`–`5`) |
| 2–7, 8–13 | Group 1 and group 2: `u8` link (off, scanning, connecting, ready, stale), `u8` phase (idle, taring, running, settling), `i32` weight in tenths of a gram (`INT32_MIN` when unavailable) |
| 14–17 | `u32` owner of the last Arm, `0` for Home Assistant or none since the start |

Teach commands of op 19. Only Arm carries a target (10–1000 tenths), and only Arm and Disarm an owner; the others require zero. The owner is a random nonzero number that a page of the app picks when it opens. It tells the page whether the reported session is its own, also after a reconnect.

- **Open** connects the scale to show its weight. It reserves nothing and also works while the machine is busy. It ends 10 seconds after the last request, so repeat it every two seconds while the weight is shown. **Close** ends it at once. Neither touches an armed or running session. A firmware update releases the scale too.
- **Arm** needs no Open. It reserves programming until the result is saved, and returns busy while anything else runs or the keypad is being programmed. Arming again changes the target and restarts the two minutes. A fresh panel press starts water.
- **Disarm** ends only a session that waits for its dose key and has the same owner. Otherwise it does nothing and returns OK. **Cancel** also stops the session's own shot, never an ordinary one. Neither discards a reached result that is settling or saving.

A taught weight describes the amount in its own record, not the current target. After a target edit the dose pours `tenths / 10 + (target − amount) × flow / 1,000,000` grams. The record is cleared with its target, on a mode change, and when the keypad teaches the dose.

Treat the history namespace, shot IDs and sample indices as unsigned 64-bit values, never JavaScript `number`. Firmware stores a random nonzero namespace before serving sync. The namespace survives normal reboots. It changes after a full NVS erase and when the firmware drops [damaged shot numbering](#stored-data). Until the stored value is confirmed, ops 5 and 6 return Storage with no body; dispensing is unaffected. Deduplicate by factory machine ID, history namespace and shot ID. Discard the in-progress cursor and rediscover the window if the namespace changes between pages; keep previous namespaces' local history separate. The live index starts at zero and is independent of the history cursor. Use expected ID zero to discover a group's current window. Subsequent requests must echo that ID; a different active/most recent shot returns stale. Advance by the number of samples returned, not by the reported end. A first returned index greater than requested means the ring lost that prefix. The ring holds 128 samples, roughly 32 seconds at 250 ms cadence. An empty window has ID zero. Weight `-32768` means no usable fresh reading for that group. If the boot number is temporarily unavailable, new shots get no ID, but stored history stays readable.

The high 32 bits of a shot ID hold the boot number. The low 32 bits count shot starts within that boot. Shots on different groups can finish out of order, but none can span a reboot.

### Shot record

Op 5 returns this 30-byte record per shot.

| Offset | Type | Content |
| --- | --- | --- |
| 0 | u32 | Sequence number, starting at 1 and one higher for each shot. The app counts missing shots by it. A shot lost to a power cut before it was saved leaves its number to the next one, so the count is a minimum. |
| 4 | u32 | Unix time at the end of the shot, 0 without a clock |
| 8 | u16 | Boot number |
| 10 | u32 | Seconds since start at the end of the shot |
| 14, 15 | u8 each | Group 1 or 2, key as in the status |
| 16 | u8 | Outcome: 0 target reached, 1 stopped, 2 aborted |
| 17 | u8 | Bit 0: by weight. Bit 1: learning shot |
| 18, 20, 22, 24 | u16 each | Duration in 0.1 s from first water, pulses, target pulses (0 while learning), target weight in 0.1 g (by weight only) |
| 26 | i16 | Final weight in 0.1 g, −32768 unknown (by weight only) |
| 28 | i16 | Overshoot correction in 0.1 g (by weight only) |

A shot appears once its weight has settled. Backflush and hot water are not included.

## Stored data

The firmware loads only the formats below. It deletes a record in any other format or with invalid content, logs `Removed unreadable record: <key>`, adds an entry to the diagnostic history and continues with the defaults. The app isn't asked.

| Data | Loads | Without a record |
| --- | --- | --- |
| Dose settings | `DOSE_CFG` v3, or v2 without taught weights | All doses unset, volumetric |
| Cleaning | `CLEANING` v1 | Default program and reminder |
| Hot water, machine name | `T_M`, `MACHINE_NAME` | Unset, factory name |
| Network | The types below | Wi-Fi and MQTT off |
| Scales | `SCALE_ID` v1 (one scale) or v2 (a pair, M29 only) | No scale |
| Counters | `USAGE` v1 | Counting starts at zero |
| Diagnostics | `DIAG` v2 | Empty |
| Shot slots | 38-byte records | Empty slot |
| Boot number, history namespace | `SHOT_EPOCH`, `SHOT_NAMESPACE` | If either is damaged or lost while the other or any shot remains, the firmware also deletes the stored shots and starts a new history. Otherwise the app would list them twice. |

- **A record that can't be read right now is never deleted.** The firmware retries, see [internals](internals.md#flash-storage).
- **Entries in the diagnostic history (op 4):** measurement 1 means deleted, 0 means the record couldn't be read.
  - A setting has code 0 with the setting as its context. Context 12 is the machine name, 13 the whole settings partition.
  - The journal itself has code 4. The entry is in the new journal.
  - Shots have code 2, context 1 and one entry for all of them. The measurement is a bit mask of the deleted slots.
- The whole settings partition is erased only if NVS reports a newer format or no spare page, twice in a row at startup. Any other error leaves it alone.

A rollback after a failed update selects the previous image and doesn't restore stored data.

## Network provisioning stays on encrypted BLE

Use characteristic `6E40000A-B5A3-F393-E0A9-E50E24DCCA9E` for settings writes and status reads. This is separate from the machine command envelope. Write with response in chunks `[1, nonzero transaction ID, chunk index, up to 17 data bytes]`. Start at index zero, use the same ID throughout, and set bit 7 of the last index. The complete payload is at most 423 bytes. A GATT write response acknowledges the chunk, not the settings save.

Send `[0]` alone to forget Wi-Fi and MQTT. Otherwise send `[type, u16 port]` followed by five NUL-terminated fields: SSID, Wi-Fi password, broker host, MQTT username, and MQTT password. Their limits before the terminator are 32, 63, 128, 64, and 128 bytes. Wi-Fi-only uses type 2, port zero, a nonempty SSID, and three empty MQTT fields.

A password field containing only `0xFF` retains the saved Wi-Fi password for the exact same SSID, or the MQTT password for the exact same broker hostname, port, and username. TLS-to-plain writes cannot retain the MQTT password. A mismatched endpoint or an MQTT keep against a Wi-Fi-only record is invalid; a keep whose stored record is missing or can't be read right now returns a storage error.

| Type | MQTT transport |
| --- | --- |
| `2` | Wi-Fi only or explicit plain MQTT on a trusted local network. Both read back as type 1, which is rejected on incoming writes. |
| `0x82` | TLS. The certificate chain must lead to the ESP-IDF public trust bundle, match the broker name, and be valid at the machine's current time. Private CAs are not provisioned. TLS failure never selects plain MQTT. |

Read `[1, transaction ID, result, link]` until the matching save result arrives: 0 saved, 1 busy, 2 storage error, 3 invalid. The link byte is 0 off or paused, 1 applying the settings or waiting for Wi-Fi, 2 waiting for MQTT, or 3 connected for the configured mode. For Wi-Fi-only, 3 only confirms Wi-Fi. Saving and connecting are separate. Read characteristic `6E40000B-B5A3-F393-E0A9-E50E24DCCA9E` for `[type, password flags, u16 port]` followed by NUL-terminated SSID, broker host, and MQTT username. Type is 1 or `0x82`. Bits 0 and 1 report whether the Wi-Fi and MQTT passwords are set; neither password leaves the machine. A read of `[0]` means the stored record can't be read right now, not that the settings are empty.

While link is 2, apps may read optional encrypted characteristic `6E400011-B5A3-F393-E0A9-E50E24DCCA9E` for one byte: 0 no known TLS verification failure, 1 clock not synchronized, 2 certificate outside its validity dates, 3 trust or broker name verification failed, 4 trust bundle unavailable. A successful connection or reconfiguration clears the failure.

SNTP starts after Wi-Fi connects even without a broker. A cold boot needs a synchronized clock before a broker certificate can pass TLS validation. Local keypad control does not wait for Wi-Fi, SNTP, or MQTT.

## Firmware update over Bluetooth

Both characteristics need an encrypted connection.

| Characteristic | Direction | Content |
| --- | --- | --- |
| `6E400008-B5A3-F393-E0A9-E50E24DCCA9E` | Write | `03`, u32 size, 64-byte signature: request an update. `02`: abort |
| The same | Read, notify | 12 bytes: version 1, phase, result, 0, u32 received, u32 size |
| `6E400009-B5A3-F393-E0A9-E50E24DCCA9E` | Write without response | u32 offset, up to 508 bytes of the image |

Phases: 0 idle, 1 waiting for the machine, 2 receiving, 3 restarting. Results: 0 none, 1 machine not idle, 2 invalid request, 3 image too large, 4 timeout, 5 disconnected, 6 aborted, 7 flash error, 8 image for another machine or board, 10 installed, 11 wrong signature.

Send up to 8 KiB and at most 48 packets per window, each as large as the MTU allows. After each window, including the last, read the confirmed offset and continue there, because packets can get lost. The machine reports its status on every phase change, every 4096 bytes and for every discarded packet. Only the connection that requested the update can send data or abort.

The app offers this update to older firmware down to `oldestUpdatableProtocol` in `mobile/src/ble/protocol.ts`. **Raise that number if this request or the transfer changes.** Firmware below it then needs USB, so change this only if there is no other way.

## MQTT

Under `brewpilot/<hardware ID>/` the machine publishes `state`, `maintenance` and `diagnostics` as JSON, and `availability` as `online` or `offline` (retained, with a last will). Unchanged maintenance data repeats once a minute. `diagnostics` is retained and sent only on changes and after a new connection. Discovery configurations are retained and sent again on every connection.

Commands go to `brewpilot/<hardware ID>/<key>/set`, **never retained**:

- The machine ignores messages delivered as retained. It uses a clean session and QoS 0 for commands, so nothing queued while it was away is executed.
- Resets, clearing diagnostics or targets, and mode changes need the one-time ticket from the current discovery configuration. A ticket is void after one attempt or a new connection. Dose tickets also expire when the doses change. Wait for the new discovery before the next action.
- MQTT 3.1.1 removes the retained flag on live delivery, so a first retained command with a valid ticket can run once. To prevent even that, make the broker reject retained messages on `brewpilot/+/+/set`.
- A busy machine rejects commands and logs the reason. The next status shows the stored value.

| Key | Value |
| --- | --- |
| `dose_<key>` | Pulses, positive integer (u32) |
| `timed_<key>` | Milliseconds, positive integer, only in Timed mode |
| `scale_<key>` | Target in g, 1–100, at most one decimal |
| `name_<key>` | Up to 32 UTF-8 bytes without control characters, empty for the key's label |
| `clear_target_<key>` | The published `payload_press`. Clears this target in the active mode |
| `confirm_mode_volumetric`, `confirm_mode_weight`, `confirm_mode_timed` | The published `payload_press` |
| `machine_name` | As in op 24, up to 32 UTF-8 bytes without control characters |
| `hot_water_ms` | Milliseconds, positive integer. Doesn't start hot water |
| `scale`, `secondary_scale` | `06:05:04:03:02:01/1/1`: address, address type, driver (0 Acaia, 1 Bookoo, 2 Felicita). An empty secondary shares the primary. The secondary exists only on machines with two groups |
| `program_weight` | Target in g to arm |
| `cancel_arm` | `PRESS`. Ends only a session that hasn't started a shot |
| `cleaning_pump_ms`, `cleaning_pause_ms`, `cleaning_cycles`, `cleaning_reminder_every` | Cleaning. Interval `0` turns the reminder off |
| `reset_*`, `clear_diagnostics` | The published `payload_press` |

`<key>` is `left_single`, `left_double`, `right_single` or `right_double`.

## Release manifest

The machine fetches one file, `https://github.com/niklasarnitz/brewpilot/releases/latest/download/firmware.json`, at most 8 KiB:

```json
{"tag":"fw-v3.0.0","notes":"New board","images":{"BrewPilot-rancilio-s27-pcb-0.4-fw-v3.0.0.bin":{"size":1700000,"signature":"<128 hex digits>"}},"releases":[{"tag":"fw-v2.0.0","notes":"Last release for PCB 0.3","images":{"BrewPilot-rancilio-s27-pcb-0.3-fw-v2.0.0.bin":{"size":1623739,"signature":"<128 hex digits>"}}}]}
```

The top-level `tag`, `notes`, and `images` describe the newest release. Optional `releases` contains older stable release entries with the same fields. The machine chooses the numerically newest stable tag above its running version whose image matches its machine and exact PCB revision and fits its update slot, regardless of entry order. The offer's notes, size, signature, release page, and image download URL all belong to that selected tag, not necessarily the latest GitHub release. In the example, a PCB 0.3 machine running v1 is offered v2 even though v3 dropped its board.

The release workflow builds this catalog from the metadata of all stable GitHub releases. It keeps an older signed image only if it is smaller than every newer one for the same target, because it can then still be the newest fit for a smaller slot. Dropped targets keep their latest image. Entries point at the original release assets, so those must stay available. Packaging fails above 8 KiB instead of dropping updates silently.

The machine checks once per start, before Bluetooth and MQTT connect, and does not retry. It skips the check if Wi-Fi or the time is not available within 15 seconds, and ends it after 15 seconds. Until a check succeeds, the update entity's latest version is unknown.

### Home Assistant update entity

The MQTT update entity adds `check_status` (`idle`, `complete`, `transport` or `format`) and `command_status` (`idle`, `accepted`, `busy`, or `stale`). The install command consumes its ticket once. Temporary machine activity does not change an unclaimed MQTT ticket, but the firmware rejects a press while the machine is busy. The machine restarts as soon as the safety checks pass and the request is saved, so MQTT may not publish `accepted` before disconnecting.

An accepted install restarts the machine with Bluetooth off. It checks again, installs only the accepted version once the boiler is confirmed full, and restarts. MQTT stays connected for progress unless the broker uses TLS. A failure is recorded as diagnostic code 18 with the update result as its measurement, or 0 if the install was interrupted or rolled back. Code 18 has no total. The machine then restarts once while idle if Bluetooth's memory was released.

`boot_target` names the last recorded install target. `boot_outcome` is `none`, `pending`, `confirmed`, `failed`, or `unconfirmed`. Selecting the new boot image can show `restarting` and 100%, but the outcome stays `pending`. After reboot, `confirmed` requires both selection evidence and the target version passing probation. If a different version passes probation, the attempt failed. A rollback image can publish this result only if it supports these attributes. If power fails before selection is recorded and the target passes probation, the attempt remains `unconfirmed`. The machine never retries the install automatically.
