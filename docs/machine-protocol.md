# Machine protocol 3

The public BLE info characteristic advertises protocol 3. All other machine reads and writes require an encrypted BLE connection. Open pairing remains available without physical confirmation; it is not an ownership or proximity check. Notifications go only to an encrypted subscriber. The app reads protected telemetry before subscribing to trigger pairing if needed.

Read `6E40000F-B5A3-F393-E0A9-E50E24DCCA9E` to open a command session. The first reply is `Hello`, with a nonzero token and request ID 0. One connection owns the command channel until disconnect, and a second paired client gets a one-byte zero on read. Use a GATT write with response for each complete request and poll by reading until the matching reply is no longer pending. Requests larger than MTU minus three need a GATT long write. BLE only holds one pending request. A write response does not mean the machine applied it.

Encode all integers little endian. The request header is `u8 version=1, u8 operation, u32 token, u32 request ID`; the reply adds `u8 result` before the payload. Total limits are 172 bytes per request and 244 per reply. Use nonzero increasing request IDs within a session. Results: `0` OK, `1` busy, `2` storage unavailable or save failed, `3` invalid, `4` stale, `5` duplicate, `6` pending. Once a valid header reaches the dispatcher, its ID is consumed even if the payload is invalid or the machine is busy. Re-read the relevant state before retrying any uncertain write, including after reconnect. Disconnect drops unclaimed requests; a request already on the machine task may finish. No operation can dispense water.

| Op | Request payload | OK payload |
| --: | --- | --- |
| 1 Settings | Empty | Opaque dose revision `u32`, mode `u8` (0 volumetric, 1 weight, 2 timed), dose fault `u8`, four targets `u32`, four length-prefixed names, four cleaning settings as in op 10, tea ms `u32`, scale present `u8` then the optional eight identity bytes from op 11 |
| 2 Health | Empty | Length-prefixed firmware, board, model; uptime seconds, boot, free heap, minimum heap, reset reason, loop and max loop µs (`u32` each); RSSI `i16`; storage stats available `u8`, used, free and total NVS entries (`u32` each); probe sampled `u8`, status and raw (`i32` each); two flow tuples `(u64 sample ms, u32 pulses, u32 last edge ms)` |
| 3 Counters | Empty | Reliable `u8`, group 1 then group 2 counters in `usage::Group` order, machine counters in `usage::Machine` order, then two cleaning counts (all counters `u64`). The final `u8` reports cleaning reminders for groups 1 and 2 (bits 0 and 1) and concurrent cleaning/brewing (bit 2). |
| 4 Diagnostics | `u8 kind, u8 index` | Kind 0: event count `u8`, then the selected event if present: stamp, measurement `i32`, code, context, source, severity (`u8` each), length-prefixed firmware. Kind 1: count and active-context mask (`u32` each), first and last stamps. Stamp is three `u32`: boot, uptime seconds, Unix seconds (zero if unavailable). |
| 5 History | `u8 starting slot` (0–19) | `u8 next slot` (20 ends the scan), `u8 storage fault`, then zero to six non-empty summaries. Each summary is the 30-byte legacy shot record followed by its `u64` durable ID. |
| 6 Live | `u8 group, u64 expected shot ID, u64 next sample index` | `u64 shot ID, u8 active, u64 first returned index, u64 next available index`, then up to 14 samples `(u64 elapsed ms, u32 pulses, i16 weight tenths)`. |
| 7 Set mode | `u32 dose revision, u8 mode, u8 confirmation=1` | Empty |
| 8 Set targets | `u32 dose revision`, four `u32` targets | Empty |
| 9 Set name | `u8 button` (0–3) then UTF-8 name to the end of the request | Empty |
| 10 Set cleaning | `u32 pump ms, u32 pause ms, u32 cycles, u32 reminder interval` | Empty |
| 11 Set scale | Six address bytes, `u8 address type, u8 driver` (on the slice 07 base: one scale for the machine) | Empty |
| 12 Reset counters | `u8 scope, u8 group, u8 counter, u8 confirmation=1` | Empty |
| 13 Clear diagnostics | `u8 confirmation=1` | Empty |
| 14 Repair doses | `u32 dose revision, u8 mode, u8 confirmation=1`, four `u32` targets, four length-prefixed names | Empty |
| 15 Set tea | `u32 milliseconds` | Empty |

Strings carry a `u8` byte length unless stated otherwise. Names are at most 32 UTF-8 bytes and empty clears the name. Targets use pulses, tenths of a gram or milliseconds depending on mode; zero is unset. A confirmed mode change clears targets and corrections while retaining names. Counter scopes 0–4 are one group counter, one machine counter, all counters in a group, one group's cleaning count, and all usage counters excluding cleaning. Unused group and counter fields must be zero. Counter resets and diagnostic clears update RAM and schedule persistence through their existing idle-write policies.

For shot sync, treat IDs as unsigned 64-bit values, never JavaScript `number`. Deduplicate history by machine and durable ID; pages can change as new shots close, so scan periodically. The live index starts at zero and is independent of the history cursor. Use expected ID zero to discover a group's current window. Subsequent requests must echo that ID; a different active/most recent shot returns stale. Advance by the number of samples returned, not by the reported end. A first returned index greater than requested means the ring lost that prefix. An empty window has ID zero. Weight `-32768` is unknown. Legacy shot pages and on-flash migration are unchanged. Legacy scale status keeps its byte count, uses packet version 2, reports the real mode and returns zero in unset or inactive weight slots.

The LAN adapter on slice 14 should authenticate HTTPS requests with `lan::authorized` before enqueueing the bounded envelope. Keep one `protocol::Session` per authorized ingress session on the machine task and pass both transports through `protocol::execute`; HTTPS handlers must not touch state, flash or live rings directly. Keep credential provisioning separate from command dispatch. Rebase onto slice 11 before adapting scale assignment, per-group weight sampling and the final scale status feed. Check pairing and notification delivery on a phone after integration.
