# BrewPilot implementation stack

Each numbered slice delivers part of the [specification](specification.md). The [decision record](decisions.md) lists exclusions and superseded proposals. Keep these three repository documents together as the reference (Q140). These are planned changes, not completed work.

The migration and rollback notes below are historical and superseded. See [Upgrade, repair, and rollback](machine-protocol.md#upgrade-repair-and-rollback) for current firmware and app behavior.

Flow meter calibration, which several slices mention, was removed after 0.2.3 together with the uncorrected Timed programming of slice 10. The [decision record](decisions.md) gives the reason.

## Each branch builds on the previous one (Q129–139)

Start from current `origin/master`. Open a stacked PR as each slice is ready, targeting its immediate predecessor. Keep every branch buildable. Split a slice if necessary, keeping preparatory refactors separate and behavior-preserving. Prefer deleting complexity over introducing new layers. Keep existing clients functional until their replacements land, but target the latest app and firmware together.

Before moving to a dependent branch:

1. Exercise the acceptance cases below and add regression tests. For firmware run `./tools/test-firmware.sh --coverage` and `./tools/build-firmware.sh` for both variants. Include affected tooling and mobile checks where applicable.
2. Require **100% reachable firmware lines, functions, regions and branches**. The existing LLVM gate measures the machine-loop binaries. Separate adapter tests alone do not establish coverage. Instrument missing first-party firmware paths, report raw counts and justify genuinely unreachable cases. Do not hide gaps by excluding files. No mobile percentage gate.
3. Obtain a fresh independent **Claude Fable 5.2, medium effort** review of the branch against its base, focused on edge cases. Use Standard 1× speed. Resolve findings, add regressions, rerun checks and verify PR CI before continuing.

After the last slice, obtain a fresh independent **GPT-6.3 Astra, medium effort**, Standard 1× integration review of the full stack against the specification. Resolve findings and rerun checks. Merge only after approval, bottom up. Report simulated and physical evidence separately. Bench testing is not a release gate.

## Branch order and acceptance cases

| # | Slice | Acceptance cases |
| --- | --- | --- |
| 01 | Atomic persistence and migration | Interrupt saves at every commit boundary. Reload old or new complete data. Migrate existing and partially programmed settings. Isolate corrupt records and keep Continuous usable. Establish coverage for affected adapters. |
| 02 | Diagnostics | A sustained condition records once, recurrence records again, the 21st evicts the oldest. Verify counts, reset reasons, missing NTP, failed writes and clearing while active. |
| 03 | Usage counters | Exercise overlapping groups, shared pump, short pours, manual stops, learning, timer rollover, independent resets, batch thresholds, flash exhaustion and reboot. |
| 04 | Cleaning | Test 4,999 vs 5,000 ms, the 100th qualifying pour, both groups washing, cancellation in pauses, independent completion and representable timing boundaries. |
| 05 | Shared doses and names | Both groups use one set. Confirmed mode change (Q114) clears all targets and corrections together. Cancel and same-mode selection preserve data. Names and counters survive. |
| 06 | Timed mode | Learn from actual dispensing, cross timer rollover, stop early and hold STOP without entering programming. Unset buttons stay closed. |
| 07 | Scale identity and Continuous | Remember selection across boot. Ignore similarly named scales. Manual water never claims a scale. Test armed calibration separately. |
| 08 | Weight recovery | Run the recovery matrix below against the real control loop and simulated BLE drivers. |
| 09 | Adaptive correction | Compare stable, noisy and outlier sequences. Verify per-button/group isolation, caps, reboot, changed targets, rejected shots and bounded writes. |
| 10 | Timed Program by Weight | Learn time without pulses. Preserve previous target on disconnect or invalid result. Verify ordinary volumetric learning still stores pulses. |
| 11 | Dual scales | Exercise one shared scale, simultaneous independent shots, loss on one group and reconnect while the phone is connected. Separate controller capacity from measured radio reliability. |
| 12 | BLE protocol | Cover authorization, named doses, settings, health, errors, counters and stable shot IDs. Check malformed, stale, duplicate and partial requests. |
| 13 | Wi-Fi and MQTT TLS | Test Wi-Fi without broker, trusted plain MQTT, certificate validation failure without silent fallback and continued local operation offline. |
| 14 | Local API | Discover by mDNS or IP. Validate BLE-provisioned credentials, reject unauthorized access and share command validation with BLE. |
| 15 | App machine identity and transport | Merge discoveries, distinguish identical names, remember last selection, indicate both transports and switch mid-operation without replaying writes. |
| 16 | App settings, diagnostics and maintenance | Exercise mode confirmation, scale assignment, cleaning, reset scope, error popups, log filters, corrupt settings and secret-free export. |
| 17 | Local shot history | Reconnect mid-shot, merge by ID, retain curves across app restart, sync overlapping history and isolate machines. |
| 18 | HA parity | Verify discovery and stable identities after rename. Check names, configuration, programming, warnings and disabled-by-default reset buttons. Reject retained destructive commands. |
| 19 | Shared OTA | Run the same validation for BLE transfer and direct download. Test wrong board, invalid signature, interrupted transfer, busy rejection, no automatic retry and offline rollback. |
| 20 | Native HA updates | Check compatible stable version discovery, install from HA Settings, progress, failure and post-reboot reporting without a phone. |
| 21 | Integration and documentation | Verify migration through the full stack, concurrent traffic, offline controls, actual firmware coverage and both builds. Update the operating guide. Complete the independent integration review. |

## Slice 01 fits the field partition without moving it

Both images use `min_spiffs`: 20 KiB NVS shared with Wi-Fi, PHY and NimBLE bonds, two 1,920 KiB OTA slots, and 128 KiB unused SPIFFS. NVS has five 4 KiB pages, each with 126 usable 32-byte entries. Budget at most 504 entries before allowing for platform data and fragmentation, leaving one page for collection. A scalar uses one entry; a blob fitting in one page uses two bookkeeping entries plus one per 32 payload bytes. A blob that spans pages can use more.

| Live data | Payload budget | NVS entries, before page splits |
| --- | --- | ---: |
| Current pulse doses, weight settings, legacy pulse keys and migration marker | 17 B and 11 B packed blobs; four legacy `u32` keys and one `u32` marker | 11 |
| Current tea, backflush, two calibrations and boot counter | Five `u32` keys | 5 |
| Current shot summaries | Twenty 30 B slots | 60 |
| Current network configuration and namespaces | Up to 423 B, saved at actual encoded length; two namespaces | 18 |
| **Current application estimate at max payload lengths** | Retains both dose sets and the legacy rollback keys | **94** |
| 02: diagnostic ring and aggregates | Budget 64 B per occurrence and 512 B for per-code counts and first/last metadata | 98 |
| 03–04: usage and cleaning | Budget 256 B for counters, including 27 × 8 B for the two-group scope | 10 |
| 05–11: shared doses, names, scale identity, cleaning settings and correction | Reserve two 256 B records. The basis includes four names at 32 B each and 80 B for two groups × four rolling corrections × five 16-bit samples. These are budgeting assumptions, not field limits. | 20 |
| 12–19: identity, network/TLS, API, OTA and larger summaries | Reserve 64 more entries, including 20 if shot records each grow past 32 B. Revisit before storing large trust material or changing record widths. | 64 |
| **Projected application budget** | Includes current data even where later slices might replace it | **286** |

The projected 218-entry difference is shared with platform data, temporary old/new records and fragmentation. It is not measured free space. Before depending on it, check NVS occupancy on field images with populated bonds, credentials and both rings, then exercise replacement and garbage collection near capacity. Current records already fit their minimum count for these formats: each compact dose, scale and shot blob fits one payload entry, and network packets have no fixed trailing padding. Repacking those blobs without eliminating a key would save no entries and could break rollback.

Slice 01 leaves the partition and existing key formats unchanged. It preserves the four legacy pulse keys, the separate `SCALE` weight configuration, calibration, network configuration and shot slots. The migration writes `DOSES` from legacy only when both `DOSES` and `DOSES_SEEN` are missing. It writes the one-entry marker after a confirmed record write or backfills it from a valid record on load. A missing blob with a surviving marker, including a blob NVS dropped after a CRC failure, is a fault. A failed marker write does not acknowledge a new save; the next load retries from the intact blob. If NVS loses both keys before a later boot, that image is indistinguishable from an unmigrated device. Firmware predating `DOSES` sees its original pulse values; edits to either copy do not merge across rollback and re-upgrade.

A history slot with invalid content is deleted at startup. A slot that fails to read for another reason leaves readable history available, but blocks new sequence allocation and history writes until a complete scan succeeds. If a suspect slot subsequently disappears, this boot continues to treat it as unreadable. The current format cannot distinguish a history slot already absent at cold boot from a slot that was never used; durable shot IDs are later work. Continuous and unrelated settings remain usable. Dose and history faults are accessible to the firmware. Slice 02 records the app-facing fault, slice 12 exposes it over the protocol, and slice 16 presents it in the app.

Both host variants simulate cuts before publication and after publication but before acknowledgement, including cuts during marker backfill. The test double also models a durable replacement whose put returns failure, and closed NVS handles that retain their numeric IDs. These are application-boundary tests. They check complete old or new values and rollback-key readability; they do not run flash drivers, emulate physical page writes or CRC recovery, flash an older binary, or exercise NimBLE bond storage. The pinned Arduino startup can erase the whole NVS partition on `ESP_ERR_NVS_NO_FREE_PAGES` or `ESP_ERR_NVS_NEW_VERSION_FOUND`, before the application reads any records.

No irreversible storage choice is needed for slice 01. If later measurements show that additional space is needed, consider using the existing unused data partition before considering a repartition. Changing its type or moving existing storage requires a separate migration and rollback decision; an ordinary application OTA does not install a new partition table.

## Slice 02 commits one diagnostic snapshot when idle

`DIAG` v2 uses a fixed 1,756-byte blob: twenty 60-byte events, eighteen 28-byte slots for per-code totals and first/last timestamps, and a 52-byte header. Appending codes within the reserved slots leaves the format unchanged. V2 reads the 1,672-byte v1 journal and upgrades it at the next idle write; old scale aborts keep their timestamps and counts, with the cause marked unknown. Firmware that only reads v1 cannot read v2 and leaves it untouched. V2 uses 57 live NVS entries before page splits, within the 98-entry reserve. A replacement temporarily needs both copies; this is a sizing estimate, not measured field occupancy.

The loop writes only when no pour, fill, wash, programming session or update is active. After a successful write it batches changes for at least 60 seconds, even when a sensor flaps. Failed writes retry after 5 seconds, doubling up to 5 minutes until a write succeeds. Power loss can discard buffered events or an unsaved clear. A stuck fill can keep the machine busy indefinitely, so its warning may be lost if the machine restarts before the fill ends.

Events and shots carry the same boot number, reserved in `SHOT_EPOCH`. If a temporary read failure delays loading `DIAG`, firmware waits to issue shot IDs because the journal may contain a higher boot number. Dispensing continues and completed shots wait in RAM. While the counter is unreadable, events count from the last committed `DIAG` snapshot, so a boot that resets before its first idle write can reuse a number.

An abnormal reset event belongs to the observing boot and carries the previous saved firmware label when available; the label can be stale if the preceding boot never saved. A persistent fault rediscovered after reboot counts as a new occurrence. Events omit UTC until this boot receives an SNTP synchronization. Notices, including routine scale-session expiry, stay out of the journal.

An unreadable or unsupported `DIAG` record blocks automatic replacement for that boot. RAM diagnostics still work, and an explicit clear can replace the record once idle. Clearing history does not disarm active conditions. Network settings distinguish missing keys from a wrong type or invalid payload when the namespace opens; a failed read-only namespace open remains indistinguishable from one that has never been created. No app, BLE or HA payloads change in this slice.

## Slice 03 counts short pours separately from shot history

Count a group beverage when its valve closes, even if the pour is too short for history. Stopping a preset early or aborting an open scale pour counts as an interruption. Stopping manual Continuous or deliberately ending keypad learning does not. Tare cancellations, programming-entry flushes, calibration and backflush are not beverages. Tea counts valve openings, including learning. Backflush counts only completed programs; the separate qualifying-pour counter and its cleaning reset belong to slice 04.

Time counters use milliseconds. Group wear includes valve-open time and pulses for all operations, including calibration, programming flushes and wash cycles; it excludes pause and closed-valve pulses. Group valve time and pump time follow the relays that each loop pass applies. Pump time does not add overlapping group or boiler demand. Uptime itself triggers a save every five minutes when idle, even if nobody dispenses water.

`USAGE` v1 stores 25 unsigned 64-bit counters, two reserved 64-bit cleaning counters, and a version in one 224-byte blob. Both images keep slots for both physical groups. That uses nine live NVS entries before page splits. Slice 04 can use the reserved slots without changing the record size; ordinary usage resets leave them alone.

Save after ten closed beverages or five minutes since the last save, at the next pass with no active operation, programming or update. If opening storage at boot fails, retry after five seconds when idle and add the stored totals to the usage collected in RAM. Failed saves also retry after five seconds when idle. A missing record starts from zero; an unreadable record blocks automatic replacement until an explicit full usage reset. Refuse scoped resets while awaiting the baseline or if the record is unreadable. Accepted resets affect RAM immediately and queue a save; acceptance does not acknowledge a flash commit. Abrupt power loss before a save can discard pending usage or resets. Simulated power cuts and exhausted writes do not measure hardware flash occupancy or page recovery.

## Slice 04 keeps cleaning counters independent of usage resets

Reuse the two physical-group slots in `USAGE` v1. A completed wash or explicit cleaning reset clears that group's reminder count and schedules an idle save. A canceled wash leaves the count alone. During a delayed load, add qualifying pours to the stored count unless the group completed a wash in the meantime. An unreadable `USAGE` record blocks writes and scoped resets until an explicit full usage reset authorizes replacement. That reset preserves new cleaning counts held in RAM and recovers the previous cleaning counts if the baseline was delayed and readable. Firmware marks counts as unreliable while a storage read or write fault remains unresolved. Ordinary write batching still applies.

`CLEANING` v1 stores the shared pump milliseconds, pause milliseconds, cycles and reminder interval in one 20-byte record. A confirmed missing record uses defaults; firmware no longer reads or removes `BF_CYCLES`. A temporary read or uncertain write blocks all changes until idle recovery. A known unreadable record stays on flash until the user confirms a validated full replacement in the app. Ordinary edits transmit only the selected fields and leave the others intact.

Each wash uses the pump time, pause and cycle limit active when it starts. Pump and pause times accept up to 4,294,967,295 ms; pumping requires a positive time, and a zero pause still applies a closed-valve frame. All transports preserve the 1–255 cycle range. The concurrent-brewing warning requires water flowing on the other group and stays on during a wash pause if that group is still pouring.

## Slice 05 stores one active dose set

`DOSE_CFG` v1 stores the mode, four targets and four optional names in one 152-byte snapshot. Names hold up to 32 bytes; empty names leave clients free to use the physical button label. The snapshot and `DOSE_CFG_SEEN` marker use eight live NVS entries before page splits. The marker prevents a missing snapshot from reviving older settings. NVS losing both keys before boot is indistinguishable from a machine that has not migrated.

Migration reads the active weight targets from `SCALE`, or reads the active pulse targets from `DOSES` or the four legacy pulse keys. Retired scale mode 2 maps to volumetric. Zero targets stay unset. Migration leaves all rollback keys unchanged; older firmware sees its original values, and changes made on rollback do not merge into a migrated snapshot. An unreadable snapshot blocks automatic dosing and dose writes while Continuous remains available.

The machine task's confirmed mode operation writes the new mode with all four targets cleared, then clears both groups' runtime corrections before the next input scan. No other settings or counters change. Cancel, same-mode selection, and unchanged target or name edits write nothing. After an ambiguous write or a boot-time storage open failure, a throttled idle reload resolves the durable settings without rebooting. Until then, firmware keeps the last readable values for readback and blocks presets and partial edits. A valid snapshot remains usable if its marker cannot be backfilled. An unreadable snapshot requires an explicitly confirmed full replacement of mode, targets and names; legacy edits cannot repair it. Unset buttons open no valve and log a transient Notice.

At slice 05, legacy BLE settings and the legacy HA dropdown cannot confirm a destructive change. They cannot switch modes or edit inactive targets; active target edits and existing calibration remain available. Legacy volumetric readback still carries the old protocol's required weight placeholders. The app's decoder cannot represent unset weights in Brew by Weight, so confirmed changes, repair and names stay internal until the replacement protocol and UI can present unset targets honestly and send a deliberate confirmation. Slice 12 owns UTF-8 validation at the protocol boundary. Slice 07 owns preventing hold-Continuous from entering keypad programming in Brew by Weight. Slice 18 replaces the HA dropdown with explicit revision-bound confirmation buttons. The firmware rejects retained deliveries and stale or spent tickets. Strict rejection of the first live retained publish requires a broker rule under MQTT 3.1.1; see [firmware setup](firmware.md).

## Slice 06 learns the applied valve-open time

Timed reuses the shared `DOSE_CFG` snapshot, storing unsigned milliseconds in the four targets. Zero stays unset. A preset latches its duration before opening and stops on the first loop pass at or after the cutoff. Keypad learning measures from the applied opening frame through the applied closing frame, excluding the entry flush and time spent waiting for a selection. A zero or out-of-range result leaves the previous target in place. Timed pours do not depend on pulses, so they do not raise no-flow warnings; the firmware still counts measured pulses for wear and history.

At slice 06, Timed is selectable through the internal confirmed-mode operation only. Legacy BLE and the old HA selector cannot select or leave Timed or write a duration as a pulse target. Earlier firmware cannot read a Timed snapshot and leaves it untouched, with Continuous still available. Slice 10 adds Timed Program by Weight; slice 18 exposes Timed mode, target editing and arm-only controls in Home Assistant.

## Slice 07 uses only the saved scale identity

`SCALE_ID` is a separate versioned record for one shared scale. It stores the BLE address bytes, address type and driver. The legacy `SCALE` record contains dose settings, never an assignment. Missing or unreadable identities leave the radio disabled for scale work. An unavailable NVS handle raises a settings fault and retries every five seconds while idle. A corrupt record needs an explicit assignment. Reassignment is an internal idle-loop settings operation until a later client can present the choice. The loop disables scale polling and retries the handoff while the old peer closes. After ten seconds it journals a fault and keeps retrying without substituting a peer. Scales must present a stable identity. A previous firmware image will ignore the new record and follow its own discovery rules.

Manual Continuous never takes the scale. In Brew by Weight, holding it keeps water running without entering keypad programming. Only an explicitly armed calibration on that group can make a fresh Continuous press start a tare. Slice 08 owns the new disconnect behavior during a weight pour, and slice 11 adds independent assignments.

## Slice 12 reserves shot IDs before dispensing

The applied opening of each extraction gets a 64-bit ID within its machine and history namespace. Its upper 32 bits hold an epoch reserved in `SHOT_EPOCH`; the lower bits count extractions in that epoch, including short pours. Firmware commits an epoch and its first-use `SHOT_EPOCH_SEEN` marker before issuing IDs. It is the only boot counter the firmware writes; the first boot after an upgrade continues above the older `BOOTS` value. Firmware skips unused IDs after restart. An unreadable counter, a counter older than a readable shot, or a missing counter with surviving evidence of prior use blocks ID allocation without blocking water. Unidentified pours are not advertised under a temporary ID. Qualifying summaries wait in RAM for a confirmed range.

The random nonzero `SHOT_NAMESPACE` value survives reboot with the log and changes after a full NVS erase. Firmware confirms both the value and `SHOT_NS_SEEN` before serving protocol 3 sync. If the value disappears with its marker intact, the machine reports a storage fault and waits for the original value instead of assigning a new identity to old records. Dispensing and legacy reads continue.

The twenty slots still use the legacy close-order sequence for v1 BLE paging. Existing 30-byte records derive their stable ID from their sequence in the reserved zero epoch, without a flash rewrite. New slots atomically store the same 30 bytes plus the little-endian ID. V1 BLE still sends only the 30 bytes, but older *firmware* cannot read the longer slots. Partial history keeps readable summaries available and still blocks legacy sequence allocation and slot writes; it does not block live IDs when the epoch can be reserved.

Each installed group keeps its active or most recent extraction's last 128 samples in RAM: a valve-opening baseline, a periodic sample up to once every 250 ms, and a valve-closure sample. Chronological sample indices expose an overwritten prefix and reset on a new ID. Groups never share a ring. The machine task samples the group's assigned scale and omits stale or ambiguous readings. Transport clients key samples by machine, history namespace, shot ID and index, keeping all 64-bit fields lossless. Reboot discards curves and any summaries that have not reached flash. See the [protocol contract](machine-protocol.md) for wire layout, dose faults and scale assignments.

## Slice 15 needs a TLS polling check on hardware

Slice 14 keeps one HTTPS socket. On each phone the app serializes status, session and command requests by factory ID, including across reconnects and address changes. The dashboard still reads the raw 20-byte status. Status and passive command reads leave the editing session alone. A second phone can replace the first phone's token if it opens an editing session, or evict its idle socket. The app renews a stale session once when fetching a dose revision for editing. HTTP 503 does not say whether the machine applied a write, and a `Duplicate` reply contains no original result. Read back the affected state before deciding whether to issue a new write.

For BLE enrollment, `[1, 2]` permits retry within the enrollment deadline. `[1, 3]` means the previously issued machine identity is missing or corrupt and stops enrollment with a service message. `[0]` or a GATT rejection for insufficient encryption or authorization means the link is unauthorized. An unreadable saved credential on the phone needs explicit re-enrollment; only a genuinely missing entry can enroll automatically.

The app waits 600 ms after each successful Wi-Fi status request before polling again, up to about 100 polls a minute before request latency. Each exchange creates a fresh native client or TLS context; Android explicitly closes the connection and iOS invalidates its URL session. There is no deliberate connection reuse. The handshake cost on the ESP32 and phone is unmeasured and can delay commands queued behind a poll. During integration, measure status and command latency, ESP32 free heap and control-loop timing while the app polls, including during an extraction and with MQTT active. Use those results to decide whether to reuse pinned connections per machine or reduce polling frequency.

## Recovery matrix for branch 08 (Q17–27)

Check valve, pump, history and learning outcomes, not just reported status. Include a second group or boiler legitimately holding the shared pump on.

- Before opening: no fresh scale data means no water. Cancel during tare. Reject old session readings.
- While pouring: disconnect repeatedly, pass two seconds and 90 seconds, and cross clock rollover. No automatic stop on elapsed time, no re-tare and no correction update.
- Recover below, exactly at and above the corrected cutoff. Only a fresh reading from the assigned scale counts. Include a stale high sample followed by a fresh low one.
- Stop manually while offline and on the same pass as reconnect. Late samples cannot reopen the valve. A valid reading below −2 g stops and warns.
- Disconnect during programming, calibration or their settling phases; retain the 90-second timeout for learning and calibration pours. Discard the result, preserve previous settings and surface the error. Disconnect after an ordinary shot closes: never reopen or learn from incomplete data.

The ordinary shot holds its valve and scale reservation until STOP or a fresh cutoff or cup-removal reading. Taring, programming and calibration stop on the loop pass that sees a lost scale or a removed cup. A missing stream warns once per observed outage. Recovered shots keep the correction they started with and record the closing reading without settling or learning. The scale can lose its zero on reboot; the firmware uses the new reading anyway. The operator must watch the pour and stop it if the reading or water level is wrong.

## Slice 09 saves learning with the target it belongs to

`DOSE_CFG` v2 is 192 bytes (eight live NVS entries before page splits, plus the existing marker). It adds eight five-sample windows to the v1 settings. Each byte represents a measured overshoot above the actual cutoff, including zero overshoot; an unused byte has a separate encoding. The estimate gives recent samples more weight and clamps extreme values to their neighbors once at least three samples exist. Until then, an eligible outlier can pull the estimate toward the cap, and the first sample alone sets the initial estimate. The applied correction cannot exceed 5 g or one quarter of the target. Canceled pours, invalid or unstable settlements, calibration, and programming do not update a window.

The same commit that changes a target clears that button's windows for both groups. A mode change clears all windows with all targets. A rename, unchanged target, or confirmed edit to another button preserves a pending settlement. Old snapshots load without learning, and firmware still writes v1 when all windows are empty. Earlier firmware cannot read a v2 snapshot and leaves it untouched, with Continuous available.

Learning changes RAM as soon as a valid plateau arrives. Save the pending windows at idle, at least 60 seconds after the last correction save attempt or confirmed settings write in this boot. A confirmed settings edit also saves the retained windows. A learning-only write failure leaves presets usable, logs once per outage and retries at the same idle rate. If flash confirms the snapshot but the migration marker cannot be confirmed, firmware logs the fault without rewriting the saved snapshot. Explicit settings edits still require the marker before acknowledging success.

Losing power before a save can discard buffered measurements. After an ambiguous settings write, the idle reload trusts the complete durable snapshot and can discard buffered learning even if the settings edit never reached flash. Neither case can pair an old correction with a new target.

## Slice 10 learns Timed presets by weight

The existing open and arm commands accept Timed. A physical dose press starts the weighed pour, and the existing weight cutoff closes the valve. Once weight settlement succeeds and water is idle, Timed saves the raw applied valve-open interval from the group's full-width clock to `DOSE_CFG` in milliseconds. It excludes tare and settlement, needs no pulses, and applies no extra minimum or overshoot compensation. Volumetric programming still estimates pulses from its recorded weight/pulse points and the final weight; calibration still learns pulses per litre.

Drips or a scale bump after closure can delay settlement or invalidate the result. The existing programming rule accepts a fresh, still-moving final reading after five seconds if the readings are still plausible and the scale and tare are valid. That reading can change the volumetric estimate. It only validates Timed learning and cannot change the measured interval.

STOP or app cancel before the cutoff, scale loss, invalid weight, and zero or unrepresentable intervals leave the saved target alone. An unconfirmed write leaves the previous target in RAM. If the write outcome is ambiguous, block presets and partial edits until an idle reload recovers the complete durable snapshot, which may contain the new duration.

## Slice 11 gives each M29 group its own scale

The M29 can save one shared peer or a pair. `SCALE_ID` v1 remains the 9-byte shared record; the 17-byte v2 record stores both group identities together. A duplicate peer is invalid even if its drivers differ. The S27 and earlier `SCALE_ID` readers reject the pair instead of picking one scale. The firmware pauses both workers before applying a pair, and resumes only after both workers accept it. The internal idle settings operation can write either format. Client protocols and assignment UI come later; legacy telemetry still reports one scale, favoring group one when both are active.

Each assigned group owns its tare, reading validity, cutoff and settlement. An ordinary pour still follows slice 08 recovery, and one lost peer cannot affect the other group's water. A shared assignment still rejects a competing weighed start with a Notice. Both groups share the dose targets, and correction windows remain separate by group and button. There is one calibration or dose-learning session; failed wet learning never saves a result. History keeps valve closure order and freezes each group's weight as it settles.

One calibration or Program by Weight session can be armed at a time. Calibration names a physical group; Program by Weight has no group selector and uses the scale assigned to the first eligible physical dose press. When both presses are eligible in the same loop pass, group one is checked first. Per-group client telemetry belongs to slice 12.

The ESP32 controller and NimBLE host each allow three BLE links: one phone and two scales. Both waiting identities can match in the same scan, including a scale that disconnects after the scan starts. The scanner listens passively for 40 ms per 100 ms interval and stops to let a matched worker connect after its old handle closes. Connection attempts still run one at a time. The adapter simulator verifies that a returning scale can reconnect during a scan started for an asleep peer while the phone stays connected. It does not measure reconnect latency, live notification gaps, Wi-Fi coexistence, or scale accuracy on hardware.

On M29 hardware, keep the phone connected and leave one assigned scale asleep. Tare and pour on the other group while repeated five-second scans overlap the pour. Measure gaps between weight notifications and compare cutoff timing and final weight with a pour that does not overlap scanning. Check whether any gap reaches 1,000 ms, when the firmware warns, suspends weight cutoff until a fresh reading arrives, and stops learning from that pour. Wake the sleeping scale during a pour and measure reconnect latency. Repeat with Wi-Fi active and swap the two groups.

## Slice 14 starts HTTPS only after enrollment

The LAN listener uses the pinned ESP-IDF HTTPS server and publishes `_brewpilot._tcp` on port 443 once it is listening. Its `id` TXT value matches the 12-character factory ID in BLE Info regardless of the service name; discovery never supplies trust material. If mDNS fails, HTTPS remains available by IP. The Wi-Fi task withdraws discovery and stops the listener on disconnect, reconfiguration or radio pause. MQTT state does not control the listener.

An encrypted BLE read triggers enrollment on the network task, even without Wi-Fi settings. The firmware generates a P-256 certificate and an independent 256-bit bearer using mbedTLS. It commits one versioned 680 B blob in `lan/identity` plus an `issued` marker before publishing credentials or starting HTTPS. Failed saves keep the same candidate in RAM for retry. A corrupt record or a missing record with a surviving marker raises a distinct diagnostic and does not rotate credentials. If NVS loses both keys across a reboot, the machine cannot distinguish that from never having enrolled. Budget 26 live entries including the marker and namespace, with no partition change, new at-rest encryption, or periodic writes.

The [machine protocol](machine-protocol.md) defines enrollment, HTTPS replies, and the single-socket client contract. BLE returns only the bearer and SHA-256 of the certificate DER. The app checks that pin over TLS before sending the bearer, including by manual IP. LAN commands use the slice 12 dispatcher on the machine task, with a session separate from BLE. LAN status uses the BLE snapshot encoder. Slice 13 allows all routes and discovery to run with Wi-Fi alone.

On both boards, record the network task’s stack high-water mark (`uxTaskGetStackHighWaterMark`) after first enrollment, a failed save and retry, and HTTPS startup. The task now has an 8 KiB stack and keeps the credential buffers and mbedTLS entropy/DRBG contexts off-stack. Keep one socket until hardware measurements show enough margin. With BLE connected and MQTT TLS active, measure the HTTPS task’s high-water mark, minimum free heap, and largest free block during a cold TLS handshake, repeated reconnects, and a second client attempting to connect. Exercise disconnect/reconnect during a command and inspect NVS occupancy with bonds, settings and rings populated. Host tests do not measure any of these margins.

The signed slice 14 builds at `b3a2860` fit the 1,966,080 B OTA slot. The S27 image was 1,561,488 B, leaving 404,592 B; the M29 image was 1,563,264 B, leaving 402,816 B. Each image has a separate 64 B signature. Remeasure both images once the final stack is in place.

## Slice 19 shares one OTA session across BLE and HTTPS

BLE and HTTPS compete for the same session. The machine loop checks readiness and boot probation before either transport writes an image. Both compare the full machine/PCB target field and verify the detached signature before selecting the boot slot. A transfer with no written progress for 30 seconds expires without queuing a retry. OTA changes no settings formats. Boot confirmation still waits for 30 seconds of uptime, BLE advertising, idle operation and confirmed boiler fullness, even with no Wi-Fi.

Protocol 3 keeps the existing encrypted BLE OTA characteristics. Direct OTA leaves Wi-Fi, MQTT and the enrolled LAN listener running. Protocol 3 reads still work, and the dispatcher rejects writes as busy. Slice 19 adds no LAN route or protocol operation that can start an install.

`firmwareUpdate::download` takes an HTTPS URL, expected length and raw 64-byte detached signature. It reserves OTA exclusively without locking controls or opening flash. The client uses the ESP-IDF trusted root bundle and follows up to two HTTPS redirects (302 or 307) for GitHub assets. Connection, redirects and header validation share a 30-second deadline. SDK DNS resolution can delay the worker, but a late result cannot open flash. Only a `200` response with the expected `Content-Length` reaches the machine loop, which checks readiness again before opening flash.

The worker uses nonblocking TLS and limits each transport read to the time remaining, including reads inside ESP-IDF's header parser. A partial TLS record cannot reset the deadline. The session expires after 30 seconds without written progress or five minutes total. The machine loop never waits on the socket.

Authenticate and reject stale or retained install commands before handing off an eligible release. Do not accept an arbitrary URL from a LAN client. Reject concurrent work rather than queueing it. Slice 20's release worker runs at priority 1 on core 0 with 12 KiB of stack; keep it off core 1, where Arduino runs the machine loop. Never call the download from the machine loop, BLE host, LAN listener or MQTT task. Treat 12 KiB as the minimum configuration until hardware measurements establish stack headroom.

`tryProgress` skips samples while flash holds the lock and marks active direct sessions so HA does not publish BLE transfers as its own. BLE reads and encrypted, subscribed Enter writers receive Busy while direct OTA owns the session, including while flash writes or the machine waits to restart. BLE never sees the direct offset or result. The worker's return value is the request's terminal result; `Installed` means the image was selected for boot, not that the reboot succeeded. Release discovery, version eligibility, command freshness, and tracking the running version after reboot stay outside this slice.

Direct OTA allows ten seconds for HA to publish `Installed` before restarting, without waiting for acknowledgement. Restart still requires a settled machine with the boiler confirmed full and no fill underway. A probe or ADC fault can therefore leave controls locked indefinitely after boot selection; the transfer deadline does not override that safety check. A power cycle boots the selected slot on probation. Direct OTA has no manual abort command; BLE abort applies only to the connection's own BLE update.

On both boards, test a signed direct update with MQTT over TLS connected, an enrolled LAN client exchanging HTTPS reads, and an encrypted BLE client connected. Compare with the same traffic without OTA. During the OTA handshake, sector erase and writes, and final validation, record minimum free 8-bit heap, the smallest sampled largest free 8-bit block, the release worker's stack high-water mark, and maximum machine-loop work time and pass-to-pass gap. Capture the measurements before restart resets them. Verify the probe and STOP processing stay responsive, brew outputs remain off during the transfer, LAN reads continue and valid writes return Busy, and MQTT and BLE stay connected until the planned restart. Repeat with a stalled or interrupted download and confirm normal commands resume without selecting a new image. Do not sign off on concurrent OTA until both profiles have sufficient heap and stack headroom and no watchdog reset or lost safety handling. Host tests do not establish those margins.
