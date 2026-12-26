# Building, testing and releasing the firmware

## Build and test

```sh
./tools/build-firmware.sh             # both machines, no upload
./tools/test-firmware.sh --coverage   # host tests with the coverage gate CI uses
```

The PlatformIO environments are `rancilio-s27` and `la-cimbali-m29-select`. [tests/README](../tests/README) lists what the host tests need and cover. They need mbedTLS 3.x or 2.28 (`brew install mbedtls@3`, `apt install libmbedtls-dev`, or set `MBEDTLS_PREFIX`), cJSON (`brew install cjson`, `apt install libcjson-dev`, or set `CJSON_PREFIX`) and `openssl`.

Everything that differs between machines lives in `src/config/machines/`. For a variant of a machine, add a configuration with its own macro and PlatformIO environment. `hasFlowMeters = false` turns off the flow interrupts and the missing-pulse warning. It does not switch to timed doses, and a pulse dose would then never reach its target.

## Update and watch a machine from a computer

The first installation needs USB. After that, the firmware accepts signed updates over Bluetooth, from the app or with a script. The scripts need [uv](https://docs.astral.sh/uv/). Only one of them can be connected at a time.

```sh
pio run -e rancilio-s27     # writes firmware.bin and firmware.bin.sig
./tools/ota-upload.py       # lists machines in range
./tools/ota-upload.py .pio/build/rancilio-s27/firmware.bin <address>
./tools/ble-monitor.py      # shows the live log
```

`ota-upload.py` needs the `.sig` file next to the image, and both inside the working directory. It reports "Installed" only after the machine confirms the restart.

The log names the subsystem first, then the FreeRTOS task, such as `[WIFI] [network] Connected`. When a buffer is full, new lines are dropped so that STOP never waits for output.

## Signed images

Firmware installs only images signed with the BrewPilot key: ECDSA P-256 over the SHA-256 of the whole image, stored as 64 raw bytes in `<image>.sig`. The public key is compiled in from `src/ota/SigningKey.h`.

- Every build signs its image. The private key comes from `FIRMWARE_SIGNING_KEY` (the PEM text) or `~/.brewpilot-keys/firmware-signing-key.pem`.
- Without a key the build still succeeds and logs `UNSIGNED`. Such an image can only be flashed over USB.
- `./tools/sign-firmware.py <image>` signs by hand. It refuses a key that doesn't match the compiled-in public key.
- **Never put the private key into the repository, a log or a chat.**
- To change the key, sign the first image that contains the new public key with the old key.

## Release

App and firmware share one version.

1. Open a PR that sets the version in `mobile/app.json`, `mobile/package.json` and `mobile/package-lock.json`, and raises `buildNumber` and `versionCode` in `mobile/app.json`.
2. Squash merge it.
3. Publish a GitHub release that creates the tag `fw-vX.Y.Z` on the resulting commit on master.

Never tag a branch: a squash merge leaves the tagged commit off master, so builds from master keep the old version and are offered the release as an update. The release workflows fail if the tag is not on master or doesn't match the app version. Don't move a published tag. Release a new version instead.

GitHub Actions builds and signs one image per machine and PCB revision, such as `BrewPilot-rancilio-s27-pcb-0.3-fw-v1.2.0.bin`, and attaches `firmware.json`. PCB releases such as `v0.3` build nothing.

- Machines read `firmware.json` from the release GitHub marks as latest. After any other release, the workflow marks the newest stable firmware release as latest again.
- `firmware.json` also lists older images that are still the newest fit for a dropped board or a smaller update slot. **Don't delete those releases or their assets.** The [protocol](machine-protocol.md#release-manifest) describes the format.
- Without the `FIRMWARE_SIGNING_KEY` secret the release fails. Only the packaging step sees the key, and it makes no network requests.
- For a new PCB revision, add an environment per machine in `platformio.ini`. Existing environments keep their revision.
