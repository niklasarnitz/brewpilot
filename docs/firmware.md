# Operating guide

> [!WARNING]
> **Experimental hardware and software: use at your own risk.** Espresso machines expose you to potentially lethal mains voltage, hot surfaces and pressurized steam. Read the [safety and liability notice](../README.md) first.

For installation see [wiring](wiring.md), for building the firmware see [development](development.md).

## Start and stop a shot

Operate the machine only while someone is watching it. Water starts and stops at the machine, with or without a phone, Wi-Fi or MQTT. After a restart the machine doesn't resume a shot. Release held keys first, then press again.

- **Dose keys** pour the saved dose. Both groups share the same four doses. A key without a dose doesn't open a valve.
- **Continuous** pours without a time limit and without a scale.
- **To stop, press Continuous (STOP) again on the same group**, whatever started the shot. The other dose keys don't stop it.
- **Hot water** runs for its saved time. Press it again to stop early.

**If the scale fails during a weight dose, the water keeps running without a limit.** Press Continuous (STOP) on that group. See [brewing by weight](#brew-by-weight).

On the S27, the light of the selected key stays on during a shot. While programming, Continuous blinks once a second. During a backflush the light runs back and forth, also in the pauses.

## Dose modes

**Doses → Dose mode** in the app sets the mode for the whole machine. **Changing the mode clears all four targets and their corrections.** Names and counters stay.

| Mode | A dose key stops after |
| --- | --- |
| Volumetric (default) | The saved number of flow meter pulses |
| Timed | The saved time |
| Brew by weight | The target weight on the scale |

## Program a dose

### At the keypad

This works in Volumetric and Timed.

1. Hold **Continuous** on an idle group for about two seconds. The water stops, and the group waits for a dose key. The other group works normally.
2. Release Continuous and press the dose key on the **same group**. Water runs and the old dose is ignored.
3. Press **Continuous** on the same group to stop and save. The dose applies to both groups.

Pressing Continuous before choosing a dose cancels.

### By weight

This teaches a volumetric or timed dose with a scale. In the app, open **Doses → Program by weight**, enter the target and press **Arm**. In Home Assistant, set **Arm Program by Weight**.

If you leave the page while Bluetooth is down, the machine can stay armed until the app reconnects or the two minutes expire. Wait for disarm before pressing a dose key for an ordinary shot.

1. Put the cup on the scale of the group you want to use and press the dose key. An armed target expires after two minutes.
2. The valve closes 5 % before the target, at most 2 g early. The drip brings the cup closer to the target.
3. Leave the cup alone until the app confirms the dose. If the final weight is off, the machine corrects the saved amount.

**Cancel** in the app or **Continuous (STOP)** ends the shot without changing the dose. Home Assistant can only cancel before the shot starts. The old dose also stays if the scale disconnects, the cup is removed, the shot takes 90 seconds, or the cup ends more than 10 g above the target.

The app then shows the dose in grams and lets you change it in steps of 0.5 g. The conversion holds for the coffee and grind you taught it with.

### Hot water

1. Hold the **hot water key** for about two seconds, then release it.
2. Press it to start and again to stop and save the time.

Only one thing can be programmed at a time, across both groups, hot water and the scale. Program by weight counts from **Arm** on, not while its page is only open. An invalid result never replaces a saved dose.

In the app, tap a key or **Hot water** on the **Doses** tab to change its amount. Tapping a key also lets you name it. Times are in seconds, with up to three decimals.

## Scales

Acaia, Bookoo and Felicita scales are supported. Set the scale to grams and disconnect other devices from it. In the app, open **Settings → Scale**, tap **Search for scales** and then **Pair**. The machine only ever connects to paired scales.

The M29 can use one scale for both groups or one per group. With one scale, only one group at a time can brew by weight.

### Brew by weight

1. Put the cup on the scale and press the dose key. Without a ready scale, no water flows.
2. The machine tares the scale, then opens the valve. If the scale doesn't reach a stable zero within three seconds, the attempt ends.
3. Leave the cup on the scale for about two seconds after the stop. The machine learns how much drips after the valve closes and stops earlier next time. Changing the target resets that.

Removing the cup stops the water. **If the scale disconnects, the water keeps running** while the machine tries to reconnect. The first new reading counts, without a new tare. If the scale restarted in the meantime, its zero may be off and the shot may stop too early or too late. Don't wait for it: watch the cup and press Continuous (STOP).

## Backflush

| Machine | Start, on an idle group |
| --- | --- |
| S27 | Hold **dose 1 or Continuous** and press the other within 150 ms |
| M29 | Press **dose 1 and dose 4** of the same group |

Press **Continuous** to cancel, also during a pause. The default is five cycles of 10 seconds pumping and 5 seconds pause, the maximum is ten cycles and 20 seconds each for pumping and pause. Change this under **Settings → Cleaning** or in Home Assistant. The app shows on the Machine tab how far the backflush is and when it ends. If it connects during a flush or pause, the time appears with the next one.

After 50 shots of at least five seconds, a group shows a cleaning reminder, in the app as **Cleaning due** on the Machine tab. Only a complete backflush or an explicit reset clears it. Interval 0 turns the reminder off.

## Warnings

| Warning | Meaning |
| --- | --- |
| No flow | A pulse-based shot got no flow meter pulse for 15 seconds |
| Boiler filling too long | The boiler has been filling for 120 seconds |
| Backflush and brewing at the same time | One group cleans while the other brews |

They never stop the water. They end by themselves. The **Machine** tab of the app lists them, together with a lost scale and other faults that are present now. New errors also open a popup. Past ones, except backflush during brewing, are under **Settings → Diagnostics**: the last 20 in the history, and how often each occurred under **Fault totals**. A failed Wi-Fi update is only in the history. The live logs are there too.

## Connect the app

Tap **Search for machines** in the app and pick yours. The app connects over Bluetooth only.

Give the machine a name under **Settings → Rename**. Home Assistant shows and changes the same name. Phones that haven't connected yet show the model instead, because anyone nearby could read a name sent before pairing. If two machines have the same name, the start screen adds their ID.

On the settings pages, **Save** appears after a change and works while the machine is idle. **Saved** means the machine confirmed it. Pull down to read the values again.

**Any phone in range can pair and change settings.** There is no code and no confirmation at the machine. Pairing encrypts the connection. The machine remembers three phones, and a fourth replaces the oldest. If a phone asks to pair again and again, remove the machine from its Bluetooth settings and pair once more.

## Wi-Fi and Home Assistant

Wi-Fi is off until you set it up. Enter a 2.4 GHz network under **Settings → Wi-Fi & MQTT**, and an MQTT broker if you want Home Assistant. The default ports are 1883, or 8883 with TLS. Wi-Fi alone is enough for the machine to find firmware updates.

- **Require TLS** checks the broker's certificate against public certificate authorities, its name and the current time. Private authorities are not supported. If the check fails, the app shows the reason and MQTT stays offline.
- Use MQTT without TLS only on a trusted local network.
- Wi-Fi and MQTT show their own state but are saved together. The machine gives a reason only for TLS problems. If one stays at **Connecting…**, check its settings.
- Passwords are never sent back to the app. An empty password field keeps the saved one, typing replaces it.
- A saved password only stays with its connection. Another network name deletes the Wi-Fi password. Another broker, port or username, or turning TLS off, deletes the MQTT password. The app says so before you save.
- To remove only the MQTT password, turn MQTT off, save, and set it up again without one. If your Wi-Fi network no longer has a password but kept its name, use **Forget network** and enter everything again.
- **Forget network** deletes the Wi-Fi and MQTT settings and turns both off.

In Home Assistant, connect the MQTT integration to the same broker with discovery on the default prefix `homeassistant`.

- It shows the machine state, the last shot, usage and warnings, and can change settings, doses, names, scales and cleaning.
- It cannot start water, stop a shot or start a backflush.
- It sets times in milliseconds.
- Entities that an update renamed disappear on their own once the machine connects. Dashboards and automations still need the new entity IDs.
- Reset buttons, the buttons that change the mode, and extra diagnostics are disabled by default. Enable them on the device page.
- **Your own automations must never send commands with retain.** See the [MQTT rules](machine-protocol.md#mqtt).

## Update the firmware

**Don't open the steam tap during an update.** The machine must be idle with a full boiler and nothing being programmed or armed. Doses and hot water are off until the update ends, but the boiler still refills if it runs dry.

- **App:** open **Settings → Firmware**, then **Check for updates** and **Install … over Bluetooth**. The phone checks and downloads over its own internet connection, so the machine needs no internet. Stay in range and keep the app open.
- **Home Assistant:** open **Firmware** on the BrewPilot device and install. The machine downloads the update itself. It restarts, stays without Bluetooth while it downloads, and restarts again. With a TLS broker, Home Assistant shows no progress in the meantime. The machine looks for updates once per start, so restart it to check again.

**Leave the machine on for at least 30 seconds after an update and until the boiler is full.** Turning it off earlier brings back the old firmware. Shots made in that time are lost if it restarts.

Nothing installs by itself, and a failed update is not retried. The old firmware keeps running, and the reason is in the diagnostic history or in the app.
