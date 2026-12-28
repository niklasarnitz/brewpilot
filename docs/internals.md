# Firmware internals

How the firmware does what the [specification](specification.md) asks for, where the code alone doesn't show why. The [machine protocol](machine-protocol.md) defines the byte formats.

## Flash storage

All settings and history live in 20 KiB of NVS, shared with Wi-Fi and the Bluetooth bonds. NVS has five 4 KiB pages with 126 entries of 32 bytes each. It needs one page for garbage collection, so at most 504 entries are usable. A scalar takes one entry. A blob takes two plus one per 32 bytes. While a blob is being replaced, both copies need space. Budget new records against that.

- **A save replaces exactly one key.** After a power cut, NVS returns either the complete old or the complete new value. Never erase a valid record first, and never spread one change over two keys.
- **"Missing", "unreadable" and "temporarily unavailable" are different.** Missing means defaults. Unreadable means the read worked but the content doesn't fit, for example after a format change. That record is deleted, see [stored data](machine-protocol.md#stored-data). Unavailable means the open or read failed, so the firmware retries every five seconds while idle and keeps the last good values.
- If a write fails and the result is unknown, only operations that depend on that record wait for an idle readback. An uncertain scale assignment blocks weight starts, not timed or volumetric shots. If the network is still waiting for its startup settings, it waits for readback rather than connecting with possibly replaced credentials.
- Continuous works in every storage state.

| Record | Content | Written |
| --- | --- | --- |
| `DOSE_CFG` | Mode, targets, names, corrections, taught weights | On every edit. Learned corrections at most once a minute while idle |
| `CLEANING` | Pump time, pause, cycles, reminder interval | On every edit |
| `SCALE_ID` | One shared scale, or a pair on the M29 | On assignment |
| `USAGE` | Usage and cleaning counters | After ten shots or five minutes, while idle |
| `DIAG` | Last 20 events and totals per code | At most once a minute, while idle. Failed writes back off up to five minutes |
| Shot slots | Last 20 shot summaries | One slot per loop pass once all valves are closed |
| Network settings, machine name | Connection settings and machine name | On every idle edit that changes them |
| `OTA_ATTEMPT` | Requested version and outcome of an installation | During an installation |
| `SHOT_EPOCH`, `SHOT_NAMESPACE` | Boot number and identity of the shot history | Once per boot, once per history |

A power cut can lose whatever is still waiting for an idle moment.

## Shot IDs

A shot ID is 64 bits: the boot number in the upper half, a running number in the lower half. The firmware takes the greater of `SHOT_EPOCH` + 1 and the diagnostic journal's boot number and saves it before issuing the first ID. Diagnostic events carry the same boot number.

If the boot number can't be read right now, shots wait in RAM without an ID and dispensing continues. If it is damaged, the firmware deletes the stored shots and starts a new history with a new random namespace, so the app never mixes up old and new shots.

Live samples stay in RAM: the last 128 per group, one every 250 ms plus one each at valve opening and closing. A restart discards them.

## What counts as what

- A shot counts when its valve closes, however short it was. Shot history starts at five seconds, and so does the cleaning reminder count.
- Stopping a preset early or aborting a weighed shot counts as an interruption. Stopping Continuous or ending keypad learning doesn't.
- Canceled tares, programming flushes and backflush are not beverages, but they do count as wear.
- Pump time counts once, even if a group and the boiler need the pump together.

## Doses

- A shot keeps the target it started with. Edits only affect the next one.
- Timed doses and timed learning measure the time the valve is actually open.
- When a dose or mode changes, a key already held down doesn't start a shot. All keys of the group have to be released first.
- If both groups press a dose key for a shared scale in the same loop pass, group 1 wins.

### Weight correction

Each group and dose has a window of the last five overshoots, measured from the actual cutoff to the settled weight. Newer samples weigh more. From three samples on, the extremes are limited to their neighbors. The correction is at most 5 g and at most a quarter of the target.

The window is part of `DOSE_CFG`, so one write changes a target and clears its window. Old corrections can never meet a new target. Canceled, interrupted or unstable shots and all programming don't update a window.

### Weight limits

| Rule | Value |
| --- | --- |
| Tare counts as zero | Fresh readings within ±0.3 g for 100 ms, within three seconds |
| Cup removed | Below −2 g, after the tare |
| Reading is stale | After one second |
| Weight has settled | ±0.2 g for 0.5 s, at least 1.5 s after closing. Program by Weight needs 1 s |
| Still moving after five seconds | Brew by Weight learns nothing. Program by Weight uses the last plausible reading |
| Program by Weight result discarded | More than 10 g above the target |
| Armed Program by Weight without a dose key | Ends after two minutes |
| Scale shown on the open Program by Weight page | Released 10 seconds after the app's last request, which it repeats every two seconds |

## Scale recovery

An ordinary weight shot holds its valve and its scale until STOP, a fresh reading at the cutoff, or cup removal. These cases must keep working. Check valve, pump, history and learning, not just the reported status:

- No fresh reading before opening: no water. STOP works during the tare.
- Repeated disconnects during a shot: no stop by time, no new tare, no correction learned.
- Recovery below, at and above the cutoff: only a fresh reading from the assigned scale counts, never an old one.
- STOP while offline, or in the same pass as the reconnect: a late reading never reopens the valve.
- Disconnect during programming: water stops, the old dose stays.
- The other group or the boiler may still need the pump.

The ESP32 allows three Bluetooth connections: one phone and two scales. Scanning is passive for 40 of every 100 ms, so the phone and the other scale stay connected. A search from the app scans actively. Scales are assigned by address and driver, never replaced by a similar one nearby.

## Tasks

| Task | Core | Job |
| --- | --- | --- |
| Arduino loop | 1 | Keypad, state, outputs and settings writes, including network settings |
| `ble`, `scale`, `network`, `release` | 0 | Radio work and the update download |

The loop never waits for the other tasks. They hand over requests, and the loop answers "busy" while water runs, something is being programmed or an update is active. When a lock is held during a flash write, the loop skips that step for one pass.

## Memory decides how updates work

Bluetooth and a TLS connection don't fit in memory together. That is why:

- the release check runs once per start, before Bluetooth and MQTT connect
- an installation from Home Assistant restarts the machine and downloads with Bluetooth off
- MQTT stays connected during that download only without TLS
- the app has no connection over Wi-Fi

A check needs 74 KB of free heap and an installation 96 KB, both with a free block of 20 KB. The diagnostic history is sent over MQTT only on changes, because it needs one large block.

## Firmware updates

Bluetooth and HTTPS share one update session, with the same checks and the same writing code. Only one can own it.

1. The loop admits an update only if the machine is idle, the boiler is confirmed full and the running image is confirmed.
2. The image names its machine and PCB revision at offset `0x120`. A mismatch aborts as soon as that field arrives.
3. The signature is checked after the last byte. Only then is the image selected for the next start.
4. The restart waits for a full boiler. With a broken probe that can take forever. Turning the machine off and on starts the new image as well.
5. The new image is on probation until it has run for 30 seconds, is visible over Bluetooth, and the machine is idle with a full boiler. Any restart before that brings back the old image. New shots stay in RAM until then.

Probation is what keeps a bad update from bricking the machine. Don't weaken it, and never make it depend on a network.

A transfer without progress ends after 30 seconds, a download after five minutes in total. Nothing is retried automatically. The requested version is stored and used up before the installation starts, so a crash can't repeat it at every start.
