# BrewPilot implementation stack

Each numbered slice delivers part of the [specification](specification.md). The [decision record](decisions.md) lists exclusions and superseded proposals. Keep these three repository documents together as the reference (Q140). These are planned changes, not completed work.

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

## Recovery matrix for branch 08 (Q17–27)

Check valve, pump, history and learning outcomes, not just reported status. Include a second group or boiler legitimately holding the shared pump on.

- Before opening: no fresh scale data means no water. Cancel during tare. Reject old session readings.
- While pouring: disconnect repeatedly, pass two seconds and 90 seconds, and cross clock rollover. No automatic stop on elapsed time, no re-tare and no correction update.
- Recover below, exactly at and above the corrected cutoff. Only a fresh reading from the assigned scale counts. Include a stale high sample followed by a fresh low one.
- Stop manually while offline and on the same pass as reconnect. Late samples cannot reopen the valve. A valid reading below −2 g stops and warns.
- Disconnect during programming, calibration or their settling phases. Discard the result, preserve previous settings and surface the error. Disconnect after an ordinary shot closes: never reopen or learn from incomplete data.
