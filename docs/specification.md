# BrewPilot product specification

How BrewPilot is supposed to work on the S27 and M29 Select. The [decisions](decisions.md) give the reasons, the [operating guide](firmware.md) explains daily use and the [internals](internals.md) cover the firmware.

## The operator controls water locally

BrewPilot assumes an attended machine with independent hardware safety devices. Café staff can operate and program volumetric or timed doses without a phone. The app and Home Assistant (HA) handle advanced settings, diagnostics and scale workflows. Neither can start water or stop ordinary dispensing. The app can cancel an active Program by Weight shot; HA can only disarm before it starts. Losing the phone, Wi-Fi or MQTT must not interrupt local operation.

- A fresh Continuous press manually stops a group shot. Consume that press until release. Ignore other dose presses during a shot. Groups, hot water and boiler filling may operate concurrently. Never resume an interrupted operation on boot or treat a held key as a fresh press.
- Continuous starts manual water without a runtime limit, scale, tare or weight tracking. A long press in volumetric or timed mode flushes the line before entering programming, as below.
- A boiler fill lasting 120 seconds or a pulse-dependent operation missing pulses for 15 seconds warns without stopping. Clear on fill completion or the next pulse/end of operation respectively. A no-flow warning alone does not invalidate a learned dose. No keypad warning patterns.
- Hot water stays time-based. An unprogrammed hot water key dispenses nothing in ordinary use. Retain physical hold-to-program, press to learn, press again to save, and early stop with the same key.

## All groups use the same four doses

One machine-wide mode selects volumetric (raw pulses), timed (stored in milliseconds), or Brew by Weight (grams). Each physical dose position has one optional name and one active target shared across groups. Show names in the app, HA, history and statistics, falling back to the physical button label. A name belongs to the key, not to the shot: renaming a key also renames its old shots. The app shows which key it is next to every name. A dose taught by weight also keeps that weight and its measured flow, so clients can show and edit it in grams.

The app's Doses tab lists the four keys and hot water with their amounts, then Program by Weight and the dose mode. Each key has a page for its name and amount. In Brew by Weight, the tab says why Program by Weight is not needed. Without a paired scale, it links to pairing.

Changing mode requires explicit confirmation in the app or a deliberate confirmed HA action. Clear all four targets and learned corrections atomically, retaining names and counters. Re-selecting the current mode clears nothing. An unset dose starts no water and reports a Notice. Do not silently convert or restore old targets.

| Mode | Hold Continuous from idle for about two seconds | How to program |
| --- | --- | --- |
| Volumetric | Stop the flush and wait for selection | Select a dose on that group, then Continuous saves the pulse count. |
| Timed | Same | Save elapsed dispensing time instead. |
| Brew by Weight | Keep dispensing manually | Set weight targets through the app or HA only. |

Wait indefinitely for selection. Continuous before selection cancels. Stop learning after one dose and leave programming. Reject zero or unrepresentable results without replacing a valid target. Reserve one programming session at a time. Other groups continue normal service. A saved change must not alter a shot already underway.

Program by Weight is a one-shot learning session for volumetric or timed mode. Opening its page in the app only connects the scale and shows its weight; everything else stays possible. The scale is released when the page closes, the phone disconnects, the app leaves the foreground or a firmware update starts. Arm it in the app or HA, then start with a physical dose key. Arm reserves programming until the result is saved, for two minutes if no dose key follows. It is refused while the keypad is being programmed, and the app says so. Leaving the page, also for another tab, ends a session armed there, not one armed in HA or on another phone. If Bluetooth drops, the app retries Disarm only when the same machine reports that the page's session is still waiting for a dose key.

Learn pulses or elapsed time for the requested weight. Close the valve 5 % before the target, at most 2 g, then correct the amount to the target by the flow measured in the second half of the shot. Preserve the previous value on failure. Limit the shot to 90 seconds. A scale disconnect or timeout stops the operation, discards the result and reports an Error with an app popup.

While taring or during the shot, app Cancel aborts only the addressed learning session, closes its valve if open and discards the result. Other shots continue. Once the target is reached and the valve closes, Cancel cannot discard the result while the machine settles and saves it.

## Scale recovery never re-tares a running shot

Select a scale explicitly on first use, remember it and allow reassignment in settings. The M29 supports one shared scale or one per group. With one shared scale, reject a competing weight start with a Notice. With two, support independent concurrent shots. Never substitute a different nearby scale.

The app shows a scale only while one is in use: in Brew by Weight and during Program by Weight. Each group shows the weight of its own scale. A shared scale shows at the group weighing with it, and once for both in between. With two scales, the Program by Weight page shows both by group and says which group has none connected. The group whose dose key is pressed first runs the session.

1. Require a ready scale before starting a weight dose. Confirm tare with fresh stable zero readings before opening water. Continuous cancels during tare. Accept a cup that is already tared.
2. Stop on reaching the corrected cutoff. A valid reading below −2 g stops the shot, warns and disqualifies it from learning.
3. **On lost or stale readings during ordinary weight dispensing, water continues with no timeout.** Keep retrying the assigned scale until stopped. Continuous must work throughout. An operator must manually stop if the scale never returns. Never act on cached readings or re-tare on recovery.
4. On the first fresh valid reading from the assigned scale at or above cutoff, stop immediately, even after a scale reboot. Below cutoff, continue monitoring. A reboot may change the scale's zero, so the reading can stop the shot early or leave water running past the intended weight. Never let a late reconnect reopen water after a stop. Exclude any interrupted shot from correction learning.
5. Persist correction separately per group and dose. Use the last five eligible stable measurements. Limit outlier influence and favor recent samples. Cap the correction at 5 g or one quarter of target, whichever is smaller. Reset both groups’ learning for a changed target. Do not learn from canceled shots, unstable results or programming.

## Cleaning and usage survive reboot

Groups can backflush simultaneously or alongside a shot on another group. Warn in app/HA during concurrent cleaning and brewing. Retain physical start combinations and Continuous cancellation, including pauses. Share configurable pump time, pause and cycle count across groups (defaults 10 s, 5 s, 5 cycles). Allow at most 20 s for each of the two times and 10 cycles.

| Scope | Independent counters on the ESP32 |
| --- | --- |
| Each group | Each of four dose buttons, Continuous, total shots, interrupted shots, completed backflush programs, shots since cleaning, valve open time, flowmeter pulses |
| Machine | Hot water uses, boiler fill count and time, pump runtime, cumulative uptime |

Count actual dispensing, including short doses, manual stops and dose-learning shots. Exclude backflush and programming-entry flushes from beverage counts. Count physical use in wear metrics, counting shared pump time only once. Renaming or reprogramming never resets usage.

Enable a per-group cleaning warning at 50 qualifying shots by default. Count shots lasting at least five seconds. Allow changing or disabling the interval. Show the warning, count and interval in app/HA. The app shows a due cleaning on the Machine tab, with the group on machines with two. Only a completed cleaning program or explicit cleaning reset clears that group’s count. No cleaning timestamp or diagnostic slot.

Allow independent, group and machine resets in app and HA. A single reset never adjusts a parent total. Disable HA reset buttons by default and reject retained reset commands. Batch usage writes after ten shots or five minutes with changes, whichever comes first, at the next idle opportunity. Abrupt power loss can lose pending increments.

## Diagnostics explain failures without wearing out flash

- The app's Machine tab lists everything that is wrong right now in one card: warnings, unreadable settings and lasting faults. An entry goes when its fault ends. Only a new Error also opens a popup.
- Notices explain routine conditions and stay transient. Warnings indicate abnormal operation that continues. Errors mean a requested operation failed. Suspicious sensor readings are diagnostic only.
- Keep the last 20 individual Warning/Error occurrences in a persistent ring. Count transitions into a condition, not repeated polls. Track per-code counts, first/last occurrence, source, severity, context, measurement, firmware version, boot number and uptime. Include NTP time when synchronized. Buffer writes until idle. Clear history and counts explicitly via app or HA without suppressing an active condition.
- The app's Diagnostics page shows machine health and the diagnostic history. The live logs and the fault totals have their own pages below it. Fault totals list each fault the machine counts, if it occurred since the last clear, with its count, first and last time, and whether it is active. A failed Wi-Fi update has no total, and cleaning while brewing is not recorded. The logs collect the last 500 lines from connecting on, whichever page is open, and stay reachable while the machine is busy or reconnecting.
- Record watchdog resets, brownouts and crashes, including previous firmware version when known. Exclude normal power cycles. Drop stored data that can't be read and carry on with defaults, without asking in the app. If storage is only temporarily unavailable, disable only the affected features, preserve manual operation and retry.
- Expose build/hardware, heap, uptime, reset reason, radio quality, control-loop timing, storage, probe and flow diagnostics. Disable optional HA diagnostic entities by default. Support app log filtering by subsystem, search, pause, clear and export. The machine sends no severity with its logs. Keep live logs in RAM. Export a diagnostic report with settings, health, counters, events and available logs, excluding secrets.
- Give each shot a stable unique ID. Keep bounded live samples per group in RAM across reconnects. Retain 20 summaries on the ESP32 for shots of at least five seconds. Sync and deduplicate available records per machine on connection. Keep history and captured curves locally on the phone until deleted. A summary cannot reconstruct missed samples.
- Keep every shot on the phone, without a limit. Load the list without curves and read a curve when its shot is opened. Between two listed shots, show how many never reached the app, at least. List a shot without a clock time next to its neighbors by number. Shots the user deleted don't count as missing.
- Show a finished shot the same way on the Machine tab and in the history: time, weight and chart. A shot without a weight shows its pulses instead. The history adds the details. Use the machine's record as soon as it has arrived. If it has no final weight, the Machine tab keeps the scale's last reading. There the shot appears as soon as it ends and stays until the next shot of its group has finished or the user closes it. Flushes of less than five seconds don't count.

## One machine identity spans reconnects

Remember multiple machines by immutable hardware ID. Reconnect to the last selection. The machine stores one name, set in the app or HA. The app remembers it per machine and shows the model without one. Only the factory name matching both the model and hardware ID counts as unnamed. The app shows the ID in Settings, on the Firmware page and on the start screen if another machine nearby or remembered has the same name. The name is never advertised. Renaming never changes identity or HA entity IDs. The app connects over BLE only. Preserve navigation and shot continuity. Reconcile uncertain writes before retrying them.

The app enters times in seconds and accepts every millisecond the machine can store, so showing and saving a learned time never rounds it. It shortens large numbers and long durations for reading. The diagnostic report keeps the raw values. The app names a group only on machines with two groups.

A running shot shows its progress to the target as one bar, by pulses, weight or time, whichever ends it. By pulses and time the bar ends at the target, because the valve closes there. By weight it has a mark at the target and room for overshoot, because the coffee still drips. Continuous and a dose being learned have no target and no bar.

A running backflush shows its whole program as one bar, with flushes and pauses, and the time until it ends. The machine sends no times, so the app counts from the last flush or pause it saw begin. Until it has seen one, it shows no time. Without updates, the bar fills the current flush or pause and waits at its end.

Settings in the app save the same way on every page. Save appears only after a real change and confirms with "Saved" once the machine confirmed the values. Leaving a page with unsaved input asks: Save, Discard or Stay. Save leaves only if it succeeded, and is not offered while the machine is busy, disconnected, another change is running or a value is invalid. If the app can't reconnect, it stops after a few attempts and returns to the start screen. While a page holds unsaved input, it stays open instead, and a message above the tabs offers a retry. Reading new values or reconnecting never replaces unsaved input, with two exceptions: changing the dose mode drops unsaved dose targets, and a typed password is dropped if its network or broker changed elsewhere. An unconfirmed write is reported and not repeated. If only the amount of a dose was saved and not its name, the page says so and keeps the name as unsaved input. While the machine is busy, input stays possible and blocked buttons are explained. Program by Weight blocks changes too, from Arm until its result is saved. Resets, pairing and mode changes are not input and apply at once.

BLE pairing remains open without physical confirmation. Expose only identification and version before authorization. Any nearby phone can pair and gain full access. Never return stored passwords.

Wi-Fi works without MQTT. The app shows both on one page, each with its own state, and saves them together. On reconnect, the app keeps unsaved input and waits for fresh network settings before allowing a save. A successful save clears the typed passwords from the fields. If the machine accepts a save but the app can't read the settings back, typed passwords stay as unsaved input and the app asks to check the settings first. It keeps a stored password while its field is empty and warns before saving deletes one. Support optional MQTT TLS alongside plain MQTT, warning that plain MQTT sends the login and all data unencrypted, so it belongs on a trusted local network and not on public networks or public servers. HA supports status, named doses, settings, scales, programming, cleaning, statistics, diagnostic history and resets. Keep Wi-Fi credentials and phone authorization in the app. No dedicated cloud service.

## Firmware upgrades require an explicit request

Check compatible stable releases once per start, before Bluetooth and MQTT connect: a check needs the memory they use. Without Wi-Fi or the time after 15 seconds, skip it until the next start. No periodic or manual check. Boiler filling never waits for it. Publish a [native HA MQTT firmware update entity](https://www.home-assistant.io/integrations/update.mqtt/) with versions, release information, progress and install command. Only offer newer versions. Never queue busy requests or install automatically.

The ESP32 downloads directly for HA requests. It restarts with Bluetooth off, installs only the requested version once the boiler is confirmed full, and restarts again. Retain phone-assisted BLE transfer without machine internet access. Share readiness checks, image writing, machine/PCB validation, signature verification, boot selection and rollback. Keep MQTT available for HA progress, except with a TLS broker: two TLS connections do not fit in memory. Reject stale retained commands. Abort stalled downloads, record the failure in the diagnostic history, restart once while idle to restore Bluetooth, and require a new explicit install request.

Confirm a new image only after at least 30 seconds running, BLE visible, idle and boiler confirmed full. An image confirmed on an earlier start only needs idle and boiler confirmed full before an update. Never require network access for confirmation. Stored data may be lost in an update, see the [update rule](../AGENTS.md#updates-may-lose-data-but-must-never-brick-the-machine).
