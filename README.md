# BrewPilot

BrewPilot is ESP32 firmware, a controller PCB and a phone app for the Rancilio S27 and La Cimbali M29 Select. It adds programmable doses by volume, time or weight, Bluetooth scales and Home Assistant.

> [!WARNING]
> **Experimental hardware and software: use at your own risk.**
> Espresso machines expose you to potentially lethal mains voltage, hot surfaces and pressurized steam. Only qualified personnel may install BrewPilot or modify the machine. Keep all independent safety devices operational.
>
> BrewPilot is an independent open-source project. To the fullest extent permitted by law, the authors and contributors provide it without warranty and disclaim liability. Mandatory statutory rights remain unaffected.

## Documentation

| Read | For |
| --- | --- |
| [Operating guide](docs/firmware.md) | Using the machine, scales, the app and Home Assistant |
| [Wiring](docs/wiring.md) | Keypad, relays and flow meters |
| [Development](docs/development.md) | Building, testing, signing and releasing the firmware |
| [Specification](docs/specification.md) | How everything is supposed to work |
| [Decisions](docs/decisions.md) | Why it works that way, and what we don't build |
| [Internals](docs/internals.md) | Storage, scale recovery, memory and updates in the firmware |
| [Machine protocol](docs/machine-protocol.md) | BLE, MQTT and the release manifest |
| [AGENTS.md](AGENTS.md) | Rules for changing the code, for people and AI agents |

## Run the app

The [app](mobile) needs a native build and Bluetooth, so Expo Go doesn't work. In `mobile/`, run `npm ci`, then `npm run ios -- --device --configuration Release` or `npm run android -- --device`.

## Licenses

| BrewPilot material | License |
| --- | --- |
| Firmware, mobile app, tools and tests | [MPL 2.0](LICENSES/MPL-2.0.txt) |
| PCB layout, schematics and original KiCad parts | [CERN-OHL-W 2.0](LICENSES/CERN-OHL-W-2.0.txt) |
| Documentation | [CC BY-SA 4.0](LICENSES/CC-BY-SA-4.0.txt) |

See [LICENSE](LICENSE) for scope, attribution, third-party notices and branding exclusions.
