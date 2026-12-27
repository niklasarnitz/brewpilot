# BrewPilot

ESP32 firmware, a controller PCB and a phone app for the Rancilio S27 and La Cimbali M29 Select espresso machines.

| Path | Contents |
| --- | --- |
| `src/` | Firmware. `src/config/machines/` holds everything that differs per machine. |
| `tests/` | Host tests of the firmware, see [tests/README](tests/README) |
| `tools/` | Build, test, signing and Bluetooth scripts |
| `mobile/` | Expo/React Native app, see [mobile/AGENTS.md](mobile/AGENTS.md) |
| `pcb/` | KiCad project, see [pcb/AGENTS.md](pcb/AGENTS.md) |
| `docs/` | How everything is supposed to work |

## Read before you change, update with the change

| Changing | Doc |
| --- | --- |
| What the machine, app or Home Assistant does | [Specification](docs/specification.md), and [decisions](docs/decisions.md) for the reasons and for what we deliberately don't build |
| Flash storage, scale recovery, tasks, memory or firmware updates | [Internals](docs/internals.md) |
| BLE, MQTT or the release manifest | [Machine protocol](docs/machine-protocol.md) |
| Operation or setup | [Operating guide](docs/firmware.md) |
| Pins, connectors or cables | [Wiring](docs/wiring.md) and [pcb/AGENTS.md](pcb/AGENTS.md) |
| Build, tests, signing or releases | [Development](docs/development.md) |
| Scale drivers | [Scale driver notes](src/ble/scales/README.md) |

- If a change alters behavior, update its doc in the same PR.
- Raise the protocol number whenever an older app or older firmware would misread or miss something it needs. Change it on both sides in the same PR: `protocol` in `src/protocol/Telemetry.h` and `newestProtocol` in `mobile/src/ble/protocol.ts`.
- Describe how it works now, not how it got there. Git has the history.
- Each fact lives in one place. Link to it instead of repeating it.
- Write docs in English. Link every new doc from this table.

## Updates may lose data, but must never brick the machine

The project is in development. An update may break everything and lose any stored data, with one exception: it must always be possible to bring firmware and app to the next version without removing the ESP32 and connecting it to a computer.

- Write no migrations and no compatibility code.
- Delete or overwrite stored data that no longer fits, so the machine carries on. Never get stuck on it.
- Don't repeat this rule in other docs.

## Where a firmware rule belongs

Each pass of [the main loop](src/main.cpp) reads the keypad ([InputHandler](src/input/InputHandler.cpp)), decides ([StateHandler](src/state/StateHandler.cpp)) and applies the outputs ([StateActor](src/output/StateActor.cpp)).

- Machine behavior, timers and transitions belong in a state handler. The handlers publish the result in [State](src/state/State.h).
- `State` says what the machine is doing, once. Derive everything else from it, as [Outputs::pump()](src/state/State.cpp) does. A second stored flag can get out of sync.
- Presentation timing stays in the output actor. [LedActor](src/output/LedActor.cpp) derives its light pattern from elapsed time, so changing it cannot affect a backflush cycle.
- Drivers handle pin setup and polarity.
- State handlers don't touch GPIOs. The one exception is the boiler probe in [BoilerStateHandler](src/state/BoilerStateHandler.cpp), which must be powered to be read. Reading the M29 keypad also drives pins, in its [matrix scanner](src/input/matrix/LaCimbaliM29ButtonMatrixHandler.cpp).
- The loop must never wait for the network, Bluetooth or a flash download. STOP has to work at any time.
- Prefer deleting complexity over adding a layer.

## Checks

- Firmware: `./tools/test-firmware.sh --coverage` and `./tools/build-firmware.sh`. Both cover both machines. CI requires 100% coverage of reachable firmware code. Justify unreachable cases and never exclude files to hide a gap.
- App: `npm run check` in `mobile/`.
- Host tests don't prove anything about wiring, radio or memory on a real machine. Say in the PR what was only simulated.

## Workflow

- Before you start, check open PRs and branches for overlapping work.
- Split larger work into stacked PRs. Each targets the one before it, builds on its own and keeps preparatory refactors separate from behavior changes.
- Before you build on a finished branch, get a fresh independent review of it against its base by **Claude Fable 5.2, medium effort**, Standard 1× speed, focused on edge cases. Resolve the findings, add regression tests, rerun the checks and wait for CI.
- After the last branch of a stack, get a fresh independent integration review of the whole stack against the specification by **GPT-6.3 Astra, medium effort**, Standard 1× speed.
- Merge only after approval, bottom up. Squash every PR.
- Release only from master: merge the version bump, then tag the resulting commit on master. Never tag a branch. Follow the [release steps](docs/development.md#release).
