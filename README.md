# BrewPilot

![BrewPilot v0.3 controller board rendered in KiCad, with some components omitted](docs/brewpilot.png)

**BrewPilot is an open-source controller for espresso machines.** It replaces the machine’s control electronics while keeping the original buttons. The board runs the pump and valves, measures water flow and keeps the boiler filled.

Want your machine to stop at 36 g of espresso? Connect a Bluetooth scale. Curious how the last shot went? Open the companion app. If you’d rather leave your phone in another room, you can still make coffee.

[Latest release](https://github.com/niklasarnitz/brewpilot/releases/latest) · [Supported machines](#supported-machines) · [Getting started](#getting-started) · [Bugs and ideas](https://github.com/niklasarnitz/brewpilot/issues)

## Why BrewPilot?

The Rancilio S27 has one brew group and individual buttons. The La Cimbali M29 Select has two groups and reads its keys in a matrix. Both need to measure water, control a pump and stop each shot at the right moment. Why build that part twice?

Our goal is a **universal espresso machine controller**. We separate the parts that vary between machines, such as keypad wiring and the number of groups, from the brewing logic they share. That way, when we add a feature like brewing by weight, owners of both machines benefit.

We publish the board design, firmware and app so others can repair their machines, adapt the controller and add support for more models.

## Supported machines

Both supported machines use the same BrewPilot v0.3 board. Each needs its own firmware and wiring.

| Manufacturer | Model | Status |
| --- | --- | --- |
| Rancilio | S27 | Supported |
| La Cimbali | M29 Select | Supported |
| Bezzera | BZ10 | Planned |
| Rancilio | Classe 5 | Planned |
| La Cimbali | M32 Bistro | Planned |
| ECM | Electronica II | Planned |

Don’t see your machine? [Tell us about it](#want-to-add-your-machine).

## What can BrewPilot do?

### Brewing

- [x] Program four dose buttons by volume or time, or run a shot manually.
- [x] Brew independently on two groups on the M29 Select.
- [x] Set a target weight for each dose button.
- [x] Teach a volumetric dose using a scale.
- [x] Program how long the hot water tap runs.

### Bluetooth scales

The scale talks directly to the controller. You don’t need your phone during the shot. BrewPilot supports compatible Acaia models, Bookoo scales advertising as `BOOKOO_SC` and the Felicita Arc.

**Brew by weight** uses the scale for every shot. Put your cup on the scale and press a dose button. BrewPilot tares the scale and stops the shot automatically.

**Program by weight** lets you put the scale away afterwards. BrewPilot uses one weighed shot to learn how much water to dispense. Future shots repeat that volume, so the weight in the cup can change if you adjust your grind.

### Cleaning and maintenance

- [x] Run automatic backflushing from the keypad and adjust the cycle count in the app.
- [x] Refill the boiler automatically and limit how long filling can run.
- [x] Monitor flow meters and read live diagnostic logs from your phone.

## Companion app

The iOS and Android app connects over Bluetooth. Watch both groups during a shot, review shot charts and change the dose assigned to a button. The controller remembers the last 20 recorded shots even when your phone is disconnected.

| Machine | Shot history | Program by weight |
| :---: | :---: | :---: |
| ![Two brew groups with a connected scale](docs/machine.png) | ![Weight and flow charts for a recorded shot](docs/shot-history.png) | ![Setting a 36 g target for the next shot](docs/program-by-weight.png) |

You can change settings and install firmware updates from your phone. Starting and stopping water stays at the machine.

## Hardware

The ESP32 provides Bluetooth and Wi-Fi. The board supports up to two brew groups and two flow meters, with outputs for the pump, group valves, boiler fill and hot water. Keypad and indicator light support depends on the machine.

[PCB layout](pcb/BrewPilot.kicad_pcb) · [Schematics](pcb/BrewPilot.kicad_sch) · [Gerber and drill files for v0.3](https://github.com/niklasarnitz/brewpilot/releases/tag/v0.3)

## Getting started

> [!WARNING]
> **Experimental hardware and software: use at your own risk.**
> Espresso machines expose you to potentially lethal mains voltage, hot surfaces and pressurized steam. Only qualified personnel may install BrewPilot or modify the machine. Keep all independent safety devices operational.
>
> BrewPilot is an independent open-source project. To the fullest extent permitted by law, the authors and contributors provide it without warranty and disclaim liability. Mandatory statutory rights remain unaffected.

### 1. Check your machine and gather the parts

Have a qualified technician confirm the model and electrical compatibility before ordering parts. The [PCB release](https://github.com/niklasarnitz/brewpilot/releases/tag/v0.3) contains files for manufacturing the bare board. You’ll need to source the components and arrange assembly separately.

You’ll also need a compatible ESP32 development board, machine-specific wiring and connectors, and a USB data cable. A scale is optional for volumetric brewing.

### 2. Install the firmware over USB

Install [Git](https://git-scm.com/) and [PlatformIO Core](https://docs.platformio.org/en/latest/core/installation/index.html). Choose a [release](https://github.com/niklasarnitz/brewpilot/releases) for your board revision. The following example uses [firmware and app v0.2.8](https://github.com/niklasarnitz/brewpilot/releases/tag/fw-v0.2.8) for PCB v0.3.

```sh
git clone --branch fw-v0.2.8 --depth 1 https://github.com/niklasarnitz/brewpilot.git
cd brewpilot
```

Disconnect the ESP32 from the machine and any external power supply. Connect it to your computer with the USB data cable and run **only the command for your machine**:

| Machine | First USB installation |
| --- | --- |
| Rancilio S27 | `pio run -e rancilio-s27 -t upload` |
| La Cimbali M29 Select | `pio run -e la-cimbali-m29-select -t upload` |

Disconnect USB after the upload succeeds. The `.bin` and `.sig` files attached to the release are for subsequent wireless updates.

### 3. Install the controller

Have the technician fit the board and verify the wiring and independent safety devices before use. The [schematic](pcb/BrewPilot.kicad_sch) and [wiring guide](docs/wiring.md) cover the keypads, relays and flow meters. They don’t provide a complete wiring plan for every machine.

### 4. Connect your phone

Use the app from the **same release as the firmware**.

| Platform | Installation |
| --- | --- |
| Android | Download and open the `.apk` from the [release assets](https://github.com/niklasarnitz/brewpilot/releases/tag/fw-v0.2.8) for the example above. |
| iOS | Accept an internal TestFlight invitation or build from source on a Mac with Xcode. |

To build the [app](mobile) from the matching checkout, run `npm ci` in `mobile/`, then `npm run ios -- --device --configuration Release` or `npm run android -- --device`. Bluetooth requires a physical phone and a native build. Expo Go won’t work.

Enable Bluetooth, open BrewPilot and tap **Search for machines**. Select your controller and accept the pairing prompt if one appears. Check that the dashboard shows your machine’s brew groups.

### 5. Program your first dose

For volumetric brewing, select **Volumetric** and use the machine’s keypad:

1. Place a cup under an idle brew group.
2. Hold **Continuous** for about two seconds. Water will flow briefly, then stop.
3. Release **Continuous** and press the dose button you want to program.
4. Press **Continuous** on the same group when you reach the desired amount. This stops the shot and saves the dose.

For [brewing by weight](docs/firmware.md#scales), set your scale to grams and disconnect it from other devices. Open **Settings → Scale**, tap **Search for scales**, then **Pair**. On the **Doses** tab, select **Brew by weight** under **Dose mode**, then tap a dose button to set its target.

## Firmware updates

After the first USB installation, you can update over Bluetooth without opening the machine. Read the [release notes](https://github.com/niklasarnitz/brewpilot/releases) and record your dose and cleaning settings before upgrading.

1. Update the companion app first, then connect to the controller.
2. Open the firmware settings and check for a compatible update.
3. Start the installation. Keep the machine idle and powered until it restarts and confirms the update.

The controller verifies the digital signature of each wireless update before booting it.

## Home Assistant

You don’t need Wi-Fi or a cloud account to brew. If you use Home Assistant, enter your Wi-Fi and MQTT broker settings in the app. Connect Home Assistant’s MQTT integration to the same broker and enable discovery.

You can then monitor group activity, see scale readings and adjust dose and cleaning settings. See the [Home Assistant setup guide](docs/firmware.md#wi-fi-and-home-assistant).

## Roadmap

The next goal is to bring the shared controller to the [four planned machines](#supported-machines). If you own one, photos of the controls and model-specific documentation can help us determine which parts of the existing design we can reuse.

## Want to add your machine?

[Open an issue](https://github.com/niklasarnitz/brewpilot/issues/new) with the manufacturer, exact model, number of brew groups and a photo of the keypad. If you have electrical schematics or know which flow meters and valves the machine uses, include those details too.

Developers can compare the [S27](src/config/machines/RancilioS27.h) and [M29 Select](src/config/machines/LaCimbaliM29Select.h) configurations. A new model may need changes to the keypad handler, electronics or app recognition. You can reuse the existing dosing, cleaning and shot history logic.

## Bugs, ideas and contributions

[Report a bug or suggest a feature](https://github.com/niklasarnitz/brewpilot/issues) · [Contributor guide](AGENTS.md) · [Firmware](src) · [Mobile app](mobile) · [Hardware](pcb)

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

## License

| Component | License |
| --- | --- |
| Firmware, mobile app, tools and tests | [MPL 2.0](LICENSES/MPL-2.0.txt) |
| PCB layout, schematics and original KiCad parts | [CERN-OHL-W 2.0](LICENSES/CERN-OHL-W-2.0.txt) |
| Documentation | [CC BY-SA 4.0](LICENSES/CC-BY-SA-4.0.txt) |

See [LICENSE](LICENSE) for scope, attribution, third-party notices and branding exclusions. BrewPilot is an independent project and has no affiliation with the machine manufacturers listed above.
