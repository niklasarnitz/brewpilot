# BrewPilot

BrewPilot is ESP32 firmware and a controller PCB for the Rancilio S27 and La Cimbali M29 Select. See the [firmware and wiring guide](docs/firmware.md) for machine selection, S27 keypad wiring and dose programming.

> [!WARNING]
> **Experimental hardware and software: use at your own risk.**
> Espresso machines expose you to potentially lethal mains voltage, hot surfaces and pressurized steam. Only qualified personnel may install BrewPilot or modify the machine. Keep all independent safety devices operational.
>
> BrewPilot is an independent open-source project. To the fullest extent permitted by law, the authors and contributors provide it without warranty and disclaim liability. Mandatory statutory rights remain unaffected.

## Monitor a machine from your phone

Every firmware build includes Bluetooth. Close any desktop BLE monitor first. In BrewPilot, tap **Scan for machines** and choose the name ending in your board’s factory MAC. The app offers **Reconnect** after the first valid status update. It cannot start or stop water, but it changes settings (doses, backflush cycles, scale targets, Wi-Fi and MQTT) and installs firmware updates. With [protocol 3](docs/machine-protocol.md), only device information is public. Reading status or logs and changing settings require an encrypted BLE connection. Any nearby phone can pair without confirmation at the machine.

The [React Native app](mobile) needs a native build, not Expo Go. From `mobile/`, run `npm ci`, then `npm run ios -- --device --configuration Release` or `npm run android -- --device`. Use a physical phone for Bluetooth. Run `npm test` in `mobile/` with Node 26.15.1, the version CI uses, for the packet and log tests.

## State handlers decide, the actor applies

`State` describes what the machine is doing. For example, it records the active dose once. The valve and the matching key light both follow that operation, so there's no separate set of LED flags to keep in sync.

Each pass through [the main loop](src/main.cpp) runs three stages in order:

1. [InputHandler](src/input/InputHandler.cpp) reads the keypad and turns contact changes into events such as a press or hold. It remembers previous samples so a held button doesn't fire a new press every pass.
2. [StateHandler](src/state/StateHandler.cpp) runs the boiler, group and tea handlers. They own the machine's timers and transitions and publish the result in [State](src/state/State.h).
3. `StateHandler::applyOutputs` rechecks scale permission and closes any unsafe shot. Only then can [StateActor](src/output/StateActor.cpp) read `const State`, drive the valves and pump, and delegate the S27 keypad to [LedActor](src/output/LedActor.cpp). When a dose ends, its LED goes out on the same pass.

### Where to put a new rule

- Machine behavior belongs in a state handler. For example, `GroupHeadStateHandler` decides when to pause or finish backflushing. The operation stays `AUTO_BACKFLUSH` during pauses even though the valve closes.
- Presentation timing stays private to the output actor. `LedActor` starts its sweep at Dose 1 when it sees a new `AUTO_BACKFLUSH`, keeps it moving during pauses and derives the position from elapsed time. No animation fields belong in `State`. Changing the light pattern cannot affect the backflush cycle.
- If it depends only on current state, derive it once in the state model. [Outputs::pump()](src/state/State.cpp) requests the pump for boiler filling or extraction on an installed group. Tea alone never requests it. A second stored pump flag could get out of sync.
- Drivers handle pin setup and polarity. [DigitalOutput](src/drivers/DigitalOutput.cpp) translates `true` to LOW for an S27 LED and remembers the last command for logging.

Some GPIO writes are part of **reading a sensor**. The [M29 scanner](src/input/matrix/LaCimbaliM29ButtonMatrixHandler.cpp) drives a row while reading its contacts. [BoilerStateHandler](src/state/BoilerStateHandler.cpp) still combines probe acquisition with fill logic: it powers the probe, waits at least 50 ms without blocking the loop, samples it and switches it off. That is the remaining place where a state handler touches GPIO directly. The actor drives the fill valve and pump.

## Verification

Run `./tools/test-firmware.sh --coverage` for both machine configurations and `./tools/build-firmware.sh` to build both ESP32 images without uploading. The [host tests](tests/README) simulate GPIOs and time; they cannot verify wiring or electrical behavior on a machine.

## Licenses

| BrewPilot material | License |
| --- | --- |
| Firmware, mobile app, tools and tests | [MPL 2.0](LICENSES/MPL-2.0.txt) |
| PCB layout, schematics and original KiCad parts | [CERN-OHL-W 2.0](LICENSES/CERN-OHL-W-2.0.txt) |
| Documentation | [CC BY-SA 4.0](LICENSES/CC-BY-SA-4.0.txt) |

See [LICENSE](LICENSE) for scope, attribution, third-party notices and branding exclusions.
