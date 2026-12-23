# Machine protocol 5

The public BLE Info characteristic (`6E400005-B5A3-F393-E0A9-E50E24DCCA9E`) advertises protocol 5. Its JSON `id` is the factory eFuse MAC in byte order: 12 uppercase hex characters, no separators, with leading zeros preserved (for example `0001ABCDEF23`). The ID is independent of the advertised name, display name and phone’s BLE peripheral identifier. The app requires a matching protocol version for everything except the signed Bluetooth firmware update, which it also offers to older firmware from protocol 2 on.

All other machine reads and writes require an encrypted BLE connection. Open pairing remains available without physical confirmation; it is not an ownership or proximity check. Notifications go only to an encrypted subscriber. Read protected telemetry before subscribing to trigger pairing if needed, even if public Info is unavailable. An early CCCD subscription cannot take over a stream from another peer; if a stream already had a subscriber, subscribe again once the link is encrypted.

Use encrypted read/notify status characteristic `6E400012-B5A3-F393-E0A9-E50E24DCCA9E`. The 20-byte frame carries version 2 at byte 0 and full unsigned wash cycles at bytes 5 and 6. Zero means idle. The old capped status and backflush setting characteristics are no longer registered.

At boot, the firmware queues a Service Changed indication for bonded peers that subscribed to it. The app discovers services and characteristics on each connection. Rediscovery after an update still depends on the phone's Bluetooth cache.

Read `6E40000F-B5A3-F393-E0A9-E50E24DCCA9E` to open a command session. The first reply is `Hello`, with a nonzero token and request ID 0. One connection owns the command channel until disconnect, and a second paired client gets a one-byte zero on read. Use a GATT write with response for each complete request. **Read the matching non-pending reply before the next write.** BLE ignores new writes until that read, even if GATT acknowledges them. If polling times out, keep reading or reconnect and re-read state before making another change. Requests larger than MTU minus three need a GATT long write. Prefer MTU 245 or higher so replies fit a single ATT read response. At a smaller MTU the client needs Read Blob support; overlapping command reads from multiple clients are not supported, because NimBLE shares the characteristic value across reads.

Encode all integers little endian. The request header is `u8 version=2, u8 operation, u32 token, u32 request ID`; the reply adds `u8 result` before the payload. Total limits are 172 bytes per request and 244 per reply. Use nonzero increasing request IDs within a session. Results: `0` OK, `1` busy, `2` storage unavailable or save failed, `3` invalid, `4` stale, `5` duplicate, `6` pending. Once a valid header reaches the dispatcher, its ID is consumed even if the payload is invalid or the machine is busy. Re-read the relevant state before retrying any uncertain write, including after reconnect. Disconnect drops unclaimed requests; a request already on the machine task may finish. No operation can dispense water.

| Op | Request payload | OK payload |
| --: | --- | --- |
| 1 Settings | Empty | Opaque dose revision `u32`, mode `u8` (0 volumetric, 1 weight, 2 timed), dose fault `u8` (0 loaded, 1 unreadable and repairable with op 14, 2 temporarily unavailable), four targets `u32`, four length-prefixed names, cleaning storage state `u8`, four cleaning values as in op 10, tea ms `u32`, primary scale present `u8` then its eight identity bytes if present, then per dose what its last Program by Weight shot measured: `u32` amount in pulses or ms, `u16` tenths of a gram, `u32` flow in micrograms per pulse or ms (all zero if not taught by weight) |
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
| 14 Repair doses | `u32 dose revision, u8 mode, u8 confirmation=1`, four `u32` targets, four length-prefixed names | Empty |
| 15 Set tea | `u32 milliseconds` | Empty |
| 16 Scale assignments | Empty | `u8 primary present`, primary identity if present, `u8 secondary present`, secondary identity if present. This read remains available when the machine blocks settings changes. |
| 17 Repair cleaning | `u8 confirmation=1`, four `u32` cleaning values in op 10 order | Empty |
| 18 Scale activity | Empty | The 14-byte activity frame below |
| 19 Teach | `u8 command, u16 target tenths`: 0 cancel, 1 open, 2 arm, 3 disarm | Empty |
| 21 Set secondary scale | M29 only: `u8 0` to clear, or `u8 1` + secondary identity to replace | Empty |
| 22 Search scales | Empty | `u8 count` (0–6), then for each scale its eight identity bytes and length-prefixed advertised name (printable ASCII, at most 20 bytes) |

Strings carry a `u8` byte length unless stated otherwise. Names are at most 32 UTF-8 bytes and empty clears the name. Targets use pulses, tenths of a gram or milliseconds depending on mode; zero is unset. A confirmed mode change clears targets and corrections while retaining names. Counter scopes 0–4 are one group counter, one machine counter, all counters in a group, one group's cleaning count, and all usage counters excluding cleaning. Unused group and counter fields must be zero. Counter resets and diagnostic clears update RAM and schedule persistence through their existing idle-write policies.

Dose fault 2 means wait and re-read Settings after idle recovery; do not offer Repair. Fault 1 allows a deliberate full replacement with op 14. The opaque dose revision belongs to the session that read it. After reconnecting or switching transports, fetch Settings again and ask for a new confirmation before submitting a stale edit. Name, cleaning, tea and scale assignment writes have no revision and use last-writer-wins semantics. Editing a name does not change the mode/target revision.

Cleaning state `0` is reliable, including defaults for a confirmed absent `CLEANING` record. Op 10 requires this state. Its nonzero mask selects fields with bits 0–3 in payload order; unselected words are ignored. State `1` means a known unreadable record; only an explicit full replacement with op 17 can save it. State `2` means storage is temporarily unavailable, including after an uncertain write. Neither command can save then; wait for idle recovery and read Settings again. In states 1 and 2 the read values are runtime fallbacks, not confirmed stored values. Cycles are 1–255, pump time must be positive, and reminder interval 0 disables reminders. Firmware retains existing `CLEANING` v1 records; machines that only stored `BF_CYCLES` start with defaults and need their old custom count re-entered.

Diagnostics events (op 4 kind 0) are a mutable index scan. Insertion at capacity or a clear can shift the events between reads without changing the count. Treat each scan as best effort: rescan from index zero, merge by stamp and event contents, and do not infer completeness from an unchanged count. History (op 5) also scans a changing ring; rescan from slot zero and deduplicate by durable identity rather than slot.

Each scale identity is six address bytes in NimBLE order, `u8 address type, u8 driver`. Op 11 accepts exactly 0, 8, 9 or 17 bytes as described above. To swap a pair, send both assignments in one 17-byte request; firmware saves the pair atomically. To edit Group 2 alone, use op 21: the machine merges the change with its current primary on the machine task and rejects the edit if no primary is assigned. One assignment is shared across an M29; with two, primary serves group 1 and secondary serves group 2. A shared scale contributes live weight only to the group that owns it. S27 rejects a secondary. Op 22 needs a command session. The first request starts a search with an empty list; each further request returns the scales found so far and keeps the search running for another five seconds. Repeat it about once a second and stop to end the search. Assigned scales are disconnected during a search so that they advertise too, and reconnect when it ends. An assignment or a firmware update ends it early. The search recognizes Acaia, Bookoo and Felicita scales by advertised name and never connects to or assigns one. It returns busy under the same conditions as an assignment. The encrypted BLE read/notify characteristic `6E40000E-B5A3-F393-E0A9-E50E24DCCA9E` and passive LAN op 18 return the same frame. The app checks this frame before accepting the transport. Op 20 (flow meter calibration, up to protocol 4) is invalid and its number stays unused. The retired scale settings, dose and history characteristics are not registered.

| Offset | Field |
| ---: | --- |
| 0 | Frame version `2` |
| 1 | Teaching: idle, open, armed, running, saving, saved, failed (`0`–`6`) |
| 2–7, 8–13 | Group 1 and group 2: `u8` link (off, scanning, connecting, ready, stale), `u8` phase (idle, taring, running, settling), `i32` weight in tenths of a gram (`INT32_MIN` when unavailable) |

Open before arming Teach. Only Arm carries a target (10–1000 tenths); other teaching operations require zero. Open and Arm respect busy state. A fresh panel press starts water. Cancel can stop its own running workflow, never an ordinary pour. Disarm only ends an unused reservation; neither command discards a reached result that is settling or saving.

A taught weight describes the amount in its own record, not the current target. After a target edit the dose pours `tenths / 10 + (target − amount) × flow / 1,000,000` grams. The record is cleared with its target, on a mode change or repair, and when the keypad teaches the dose.

Treat the history namespace, shot IDs and sample indices as unsigned 64-bit values, never JavaScript `number`. Firmware stores a random nonzero namespace and a separate first-use marker before serving sync. The namespace survives normal reboots and changes after a full NVS erase. A missing namespace with its marker intact does not relabel old shots. Until the stored value and marker are confirmed, ops 5 and 6 return Storage with no body; dispensing is unaffected. Deduplicate by factory machine ID, history namespace and shot ID. Discard the in-progress cursor and rediscover the window if the namespace changes between pages; keep previous namespaces' local history separate. The live index starts at zero and is independent of the history cursor. Use expected ID zero to discover a group's current window. Subsequent requests must echo that ID; a different active/most recent shot returns stale. Advance by the number of samples returned, not by the reported end. A first returned index greater than requested means the ring lost that prefix. The ring holds 128 samples, roughly 32 seconds at 250 ms cadence. An empty window has ID zero. Weight `-32768` means no usable fresh reading for that group. Unreadable shot identity metadata blocks new IDs without hiding readable history; the diagnostic distinguishes damaged metadata from a failed reservation write.

## Upgrade, repair, and rollback

Use the matching app and firmware. An app that finds older firmware offers only the Bluetooth firmware update. Record any settings you need from an older image before upgrading. Unsupported records do not trigger conversion or erasure; the firmware handles each record separately.

| Data | What the current release does |
| --- | --- |
| Dose presets | Loads `DOSE_CFG` v3, including names, corrections and taught weights. A v2 record loads without weights and becomes v3 on the next dose write. It does not import `DOSES`, `SCALE`, or older pulse keys. If both `DOSE_CFG` and its first-use marker are absent, presets start unset. A `DOSE_CFG` v1 or other unreadable snapshot disables presets; use a confirmed full replacement (op 14). Continuous remains available. |
| Cleaning | Keeps valid `CLEANING` v1. If only `BF_CYCLES` exists, cleaning uses defaults; re-enter the custom cycle count. An unreadable `CLEANING` record needs confirmed repair (op 17). |
| Machine shot slots | Reads 38-byte records with durable shot IDs. At startup it deletes a slot whose content is invalid, such as an obsolete 30-byte record, and logs `Removed invalid record in slot N`; the app keeps its own copy. A slot that fails to read for another reason, or cannot be deleted, leaves readable records intact and blocks new slot writes until it reads or is deleted. |
| Diagnostics | Loads `DIAG` v2. It reports `DIAG` v1 as unreadable and leaves it in flash. An explicit Clear diagnostics (op 13) allows replacement with a v2 journal on the next eligible idle write. |
| Scale assignments | Keeps valid `SCALE_ID` v1 (one shared peer) or v2 (two peers on M29 only). If the assignment is missing or unreadable, choose a scale explicitly (op 11); the firmware does not infer a peer from old dose data. |
| App shot history | Keeps shots and curves saved by factory ID. The app no longer shows shots that earlier app versions saved by machine name; it leaves them in the phone's database. |

During OTA probation, completed shots can appear in RAM when history is healthy. The new image leaves flash shot slots untouched until confirmation, and a reset before then loses unsaved shots. Confirmation removes the probation write guard; storage faults still block writes. The guard covers shot slots only. Automatic rollback selects the prior image without restoring NVS. After a manual downgrade, older firmware may not read newer records; firmware up to 0.2.3 reports a `DOSE_CFG` v3 snapshot as unreadable and keeps dose keys locked until a confirmed replacement. Edits made in different formats do not merge.

## Network provisioning stays on encrypted BLE

Use characteristic `6E40000A-B5A3-F393-E0A9-E50E24DCCA9E` for settings writes and status reads. This is separate from the machine command envelope. Write with response in chunks `[1, nonzero transaction ID, chunk index, up to 17 data bytes]`. Start at index zero, use the same ID throughout, and set bit 7 of the last index. The complete payload is at most 423 bytes. A GATT write response acknowledges the chunk, not the settings save.

Send `[0]` alone to forget Wi-Fi and MQTT. Otherwise send `[type, u16 port]` followed by five NUL-terminated fields: SSID, Wi-Fi password, broker host, MQTT username, and MQTT password. Their limits before the terminator are 32, 63, 128, 64, and 128 bytes. Wi-Fi-only uses type 2, port zero, a nonempty SSID, and three empty MQTT fields.

A password field containing only `0xFF` retains the saved Wi-Fi password for the exact same SSID, or the MQTT password for the exact same broker hostname, port, and username. TLS-to-plain writes cannot retain the MQTT password. A mismatched endpoint or an MQTT keep against a Wi-Fi-only record is invalid; a missing or unreadable record needed for a keep returns a storage error.

| Type | MQTT transport |
| --- | --- |
| `2` | Wi-Fi only or explicit plain MQTT on a trusted local network. Both are still stored and read back as type 1, which is rejected on incoming writes. |
| `0x82` | TLS. The certificate chain must lead to the ESP-IDF public trust bundle, match the broker name, and be valid at the machine's current time. Private CAs are not provisioned. TLS failure never selects plain MQTT. |

Read `[1, transaction ID, result, link]` until the matching save result arrives: 0 saved, 1 busy, 2 storage error, 3 invalid. The link byte is 0 off or paused, 1 applying the settings or waiting for Wi-Fi, 2 waiting for MQTT, or 3 connected for the configured mode. For Wi-Fi-only, 3 only confirms Wi-Fi. Saving and connecting are separate. Read characteristic `6E40000B-B5A3-F393-E0A9-E50E24DCCA9E` for `[type, password flags, u16 port]` followed by NUL-terminated SSID, broker host, and MQTT username. Type is 1 or `0x82`. Bits 0 and 1 report whether the Wi-Fi and MQTT passwords are set; neither password leaves the machine. A read of `[0]` indicates an unreadable stored record, not empty settings.

While link is 2, apps may read optional encrypted characteristic `6E400011-B5A3-F393-E0A9-E50E24DCCA9E` for one byte: 0 no known TLS verification failure, 1 clock not synchronized, 2 certificate outside its validity dates, 3 trust or broker name verification failed, 4 trust bundle unavailable. A successful connection or reconfiguration clears the failure. The four-byte save and link response is unchanged.

SNTP starts after Wi-Fi connects even without a broker. A cold boot needs a synchronized clock before a broker certificate can pass TLS validation. Local keypad control does not wait for Wi-Fi, SNTP, or MQTT.

Firmware from before these modes cannot read Wi-Fi-only or TLS records. It leaves networking off and the record in storage; reinstall compatible firmware to read it again, unless it was replaced or erased in the meantime.

## Enroll for LAN over encrypted BLE

Read characteristic `6E400010-B5A3-F393-E0A9-E50E24DCCA9E` on an encrypted BLE connection. Reads start enrollment when needed and return one of these byte sequences:

| Bytes | Meaning |
| --- | --- |
| `[0]` | Unauthorized if the callback runs without encryption. The GATT security gate normally rejects the read before the callback runs. |
| `[1, 1]` | Pending. Read again until ready or failed. |
| `[1, 2]` | Retryable enrollment failure. This read requests another attempt. If a save failed after key generation, the network task retries with the same credentials while the machine stays powered. |
| `[1, 3]` | Stored identity is corrupt, or the identity is missing but its issued marker survives. Stop polling and show a setup error. The machine keeps the stored record, logs `SettingsUnreadable` with setting context 11 (`LanIdentity`), and provides no automatic rotation or repair. |
| `[1, 0, 32-byte certificate SHA-256, 64 lowercase ASCII hex bearer bytes]` | Ready. The 98-byte GATT value has no terminator; use a long read if needed. |

Enrollment works without Wi-Fi or MQTT. Store the pin and bearer securely against the immutable machine identity from BLE. Repeated enrollment returns the same machine credentials. The certificate private key and Wi-Fi/MQTT passwords never leave the machine.

## LAN carries the same command envelopes over HTTPS

Discover `_brewpilot._tcp` or enter the machine's IP. Port is 443. TXT `id` matches the factory ID in BLE Info: 12 uppercase hex characters in eFuse MAC byte order, including leading zeros (for example `0001ABCDEF23`). The ID stays fixed when a name changes. Discovery is untrusted: verify SHA-256 of the presented leaf certificate's DER against the BLE pin during the TLS handshake, **before** sending the bearer. The machine uses a self-signed certificate; hostname and IP are not its trust anchors. Never fall back to HTTP, accept an unknown pin, or forward credentials on redirects.

Send `Authorization: Bearer <64 ASCII hex bytes>` on every route. Success responses use `Content-Type: application/octet-stream` and `Cache-Control: no-store`.

Use **one HTTPS connection per machine and serialize all routes**, including status polls, session creation and commands. The firmware supports one socket and one LAN editing session across all enrolled phones. Status and passive reads leave the editing session alone. Open a session only for a write or to read the dose revision before an edit. A second phone opening an editing session replaces the first phone’s LAN token; a new connection can also evict an idle socket. Use BLE as a fallback when LAN is contended or unavailable.

| Route | Body | HTTP 200 response |
| --- | --- | --- |
| `POST /v3/session` | Empty | The same 11-byte `Hello` reply as BLE, with a new nonzero LAN session token and request ID zero. Opens a session that survives HTTP connections and replaces any previous LAN session. It does not replace a BLE session. |
| `POST /v3/command` | One 10–172 byte v2 request envelope, with `Content-Length` | One complete v2 reply envelope (11–244 bytes), including the dispatcher result. |
| `GET /v3/status` | Empty | The same 20-byte v2 snapshot as BLE. No envelope, session token, or version-negotiation header. |

On LAN, a command envelope with token zero and a nonzero request ID can use the read operations. The reply echoes the zero token and request ID. These reads never consume IDs from the editing session and may reuse request ID 1. A passive Settings read returns zero in the revision field; fetch Settings with the editing token before using a dose revision. A token-zero write is invalid.

HTTP 401 means the bearer is missing or incorrect; 400 means the body was too short or the route requires an empty body; 408 means the body read failed or timed out; 413 means the request exceeds the size limit. A command with a body in range gets its validation result in the HTTP 200 protocol reply. HTTP 503 means no snapshot, a busy command slot, or no command reply within 500 ms. Non-200 responses are not protocol envelopes.

A request already claimed by the machine can complete after a timeout or disconnect. If the outcome of a write is uncertain, read back the affected setting or counter through LAN or BLE before deciding whether to write again. Never replay the original request automatically. `Duplicate` means the current request ID was consumed and carries no original result; `Stale` does not tell you whether an earlier write succeeded either.

The network task withdraws discovery and stops HTTPS on Wi-Fi disconnect, reconfiguration, or radio pause. A station disconnect event latches until the task can act, even if Wi-Fi reconnects between polls. Shutdown is asynchronous; it drops unclaimed work and invalidates the LAN session when the listener stops. Open a new session after reconnect. MQTT availability does not control HTTPS or mDNS.

## Install a compatible firmware release over LAN

Both methods on `/v3/firmware` use the same pinned HTTPS and bearer as the binary routes. Neither needs a LAN session token. `GET` takes an empty body and returns `application/json` with `Cache-Control: no-store` and a body of at most 4096 bytes:

| Members | Meaning |
| --- | --- |
| `installed_version`, `latest_version`, `release_summary`, `release_url` | Firmware running now, newest compatible stable release (or installed version if none), release notes excerpt, and GitHub release page. Decoded limits: 96, 96, 255, and 100 UTF-8 bytes, respectively. |
| `phase`, `update_percentage`, `install_result` | `idle`, `checking`, `installing` or `restarting`; transfer percent or `null`; numeric result from the firmware update protocol, with 0 until a result is available. |
| `ready`, `check_failed` | Whether an install can be admitted now and whether the last release check failed. |
| `boot_id`, `boot_confirmed` | A random unsigned 32-bit JSON integer stable for the current boot, and a boolean that becomes true once probation passes. The boot ID is independent of the diagnostics counter. |
| `ticket`, `request_id` | Lowercase 32-character hex strings or `null`. A ticket authorizes one install and expires after 60 seconds. `request_id` echoes the accepted LAN ticket and clears on reboot or HA admission. Rejected requests leave the current outcome unchanged. |

`POST` takes exactly the 32 ASCII bytes of `ticket`, with no terminator, wrapper, URL, or signature. An empty `202` means the machine admitted the request; it does not mean the new firmware booted. `409` means the offer is stale, unavailable, or the machine is busy. Incorrect bodies get `400`, invalid authorization gets `401`, and incomplete reads get `408`. A new check, loss of Wi-Fi, or admission through LAN or Home Assistant revokes outstanding tickets. Reading an outstanding ticket does not extend its expiry.

Record `boot_id` before `POST`. If the response is lost, a matching `request_id` on the same boot confirms admission. On a changed boot ID, wait for `boot_confirmed` and compare `installed_version` with the requested release. If an admitted attempt comes back on the old version, it did not complete; an uncertain `POST` with no admission evidence stays unconfirmed. Do not replay the `POST` automatically. The machine chooses and verifies the signed image itself; this route does not accept an upload or cancel an install.

## Firmware discovery and Home Assistant status

`POST /v3/firmware/check` uses the same pinned HTTPS and bearer, needs no session token, and takes an empty body. An empty `202` acknowledges the request. It does not guarantee that a check started: the machine drops the request when busy or on cooldown. Poll `GET /v3/firmware` for status. This route never installs firmware and does not require an MQTT broker.

The machine fetches one file, `https://github.com/niklasarnitz/brewpilot/releases/latest/download/firmware.json`, at most 8 KiB:

```json
{"tag":"fw-v3.0.0","notes":"New board","images":{"BrewPilot-rancilio-s27-pcb-0.4-fw-v3.0.0.bin":{"size":1700000,"signature":"<128 hex digits>"}},"releases":[{"tag":"fw-v2.0.0","notes":"Last release for PCB 0.3","images":{"BrewPilot-rancilio-s27-pcb-0.3-fw-v2.0.0.bin":{"size":1623739,"signature":"<128 hex digits>"}}}]}
```

The top-level `tag`, `notes`, and `images` keep the original single-release format. Optional `releases` contains older stable release entries with the same fields. The machine chooses the numerically newest stable tag above its running version whose image matches its machine and exact PCB revision and fits its update slot, regardless of entry order. The offer's notes, size, signature, release page, and image download URL all belong to that selected tag, not necessarily the latest GitHub release. In the example, a PCB 0.3 machine running v1 is offered v2 even though v3 dropped its board. Legacy single-release manifests remain readable; older firmware that does not understand `releases` still sees only the top-level release.

The release workflow builds this catalog at release time from paginated stable GitHub release metadata: tags, release bodies, binary asset names/sizes, and matching `.bin.sig` assets. Historical releases need no manifest. Unsigned assets are skipped. For each target, collection retains an older signed image only when it is smaller than every newer signed image for that target, including the current build: it can still be the newest fitting choice for a smaller slot. Dropped targets keep their latest signed images too. Only then does collection download the retained 64-byte detached signatures through their GitHub asset API URLs; it never downloads historical binaries. This network step has no build signing key, and the separate packaging/signing step makes no network requests. No previous catalog is merged, so deleted releases or assets cannot survive as stale entries. Machines never scan release history.

Retained entries reference the original release assets; those assets must remain available for already published catalogs. Packaging fails if the complete compact catalog exceeds 8 KiB rather than silently dropping compatible updates.

A failed check withdraws tickets but keeps the previous release details visible. The machine retries after two minutes for a transport failure or a missing file, or after 15 minutes for a malformed manifest, and doubles that delay up to one hour. Checks run at most once every 90 operating seconds. Manual checks respect that limit and are dropped when the machine is busy or already checking.

The MQTT update entity adds `check_status` (`idle`, `complete`, `transport` or `format`) and `command_status` (`idle`, `accepted`, `busy`, `rate_limited`, or `stale`). The install command consumes its ticket once. Temporary machine activity or low heap does not change an unclaimed MQTT ticket, but the firmware still rejects a press if it cannot admit the install at that moment.

`boot_target` names the last recorded install target. `boot_outcome` is `none`, `pending`, `confirmed`, `failed`, or `unconfirmed`. Selecting the new boot image can show `restarting` and 100%, but the outcome stays `pending`. After reboot, `confirmed` requires both selection evidence and the target version passing probation. If a different version passes probation, the attempt failed. A rollback image can publish this result only if it supports these attributes. If power fails before selection is recorded and the target passes probation, the attempt remains `unconfirmed`. The machine never retries the install automatically.
