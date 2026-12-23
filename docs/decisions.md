# BrewPilot decisions

These decisions explain the [specification](specification.md) and constrain the [implementation stack](implementation-plan.md). References point to the [design interview](https://ampcode.com/threads/T-01a297c9-0155-712f-9d59-800054cd67f1). Later answers supersede earlier proposals.

## Decisions that changed during the interview

| Questions | Final decision and reason |
| --- | --- |
| Q3–6, Q9, Q14 | Attended operation permits long pours and concurrent boiler filling. Warn on prolonged filling or missing pulses without cutting water. The operator remains responsible for stopping. |
| Q11–12, Q19, Q26–27 | Unlimited retries replace the two-second proposal and 90-second limit for an open ordinary weight shot. A lost scale can leave water running indefinitely. Recovery uses the first fresh assigned reading without re-taring, even after a reboot. A changed zero can stop the shot early or let it overshoot. Cup removal is a measured condition and still stops water. Learning keeps the 90-second pour limit and aborts on disconnect. |
| Q21, Q32 | Manual Continuous is entirely scale-independent and never starts a scale session. |
| Q29–36, Q45, Q54, Q109–112 | Q109 replaces per-group modes. Both panels must behave identically. One mode, four names and four targets. Switching clears targets. Independent scales and corrections account for physical differences. |
| Q31, Q40–42 | Persist weight correction across reboots but relearn after a target change. Ordinary volumetric and timed shots get no overshoot compensation; only Program by Weight corrects the amount it saves. |
| Tester feedback after 0.2.3 | Flow meter calibration is removed: a tester programmed 42 g, got 46 g and read “250 ml” as the saved dose. Doses stay in pulses. A dose taught by weight keeps its grams and the flow of the second half of that shot, which corrects the saved amount and converts later gram edits. Program by Weight closes 5 % early, at most 2 g. Only weighed shots get a chart; a pulse count rising over time tells the user nothing. The app still stores every sample. The curve runs on until the weight settles, so an overshoot shows above the target line, and the finished chart stays until the user closes it or the next pull starts. |
| Q24, Q70, Q81, Q89 | App and HA may clear diagnostics and reset statistics. HA reset controls default to disabled. Retained commands must never repeat a reset. |
| Q62–81 | Count usage offline. No backflush timestamp or calendar trigger. Cleaning reminders use qualifying pours. Broader maintenance calculations belong in the app. Avoid arbitrary backflush limits. |
| Q82–88, Q93–96, Q106 | Anyone nearby may pair. Encryption protects traffic but does not establish ownership. No roles, physical pairing gate or device-management UI. LAN access for the app was [dropped to free memory](https://github.com/niklasarnitz/brewpilot/issues/112). |
| Q89, Q98–104 | HA can initiate a signed firmware download through its native update entity. No automatic installs, beta channel or user-requested downgrade. Automatic rollback remains essential. |
| Q121–123 | Keep detailed curves and long-term history on the phone to limit ESP32 flash use. Diagnostic export does not include configuration backup or restore. |

## Scope boundaries

- Q37–43, Q48–58: No recipe profiles, per-button modes, preinfusion, dedicated flush shortcut, programming inactivity timeout, programming lock, keypad factory reset or unprogrammed tea dispensing. A short programmed dose can serve as a flush.
- Q59–80: No separate detergent and rinse programs. The controller cannot tell which cleaning agent was used.
- Q90–97: No remote water start, remote stop of ordinary dispensing or BrewPilot cloud service. The app's Cancel stops only an active Program by Weight pour and discards learning. HA can disarm it before it starts. Existing HA or VPN access remains possible.
- Slice 13 MQTT trust: TLS uses the firmware's public CA bundle and verifies the broker hostname and certificate dates. Private CAs and certificate pins are not provisioned. The app selects TLS when enabling MQTT; plain MQTT requires an explicit choice on a trusted local network. TLS failures never switch the transport.
- Q124–128: Keep compile-time images for S27 and M29 Select. Both have flowmeters. A future meterless configuration must omit volumetric functions and retain timed, weight and manual use. No third machine, dynamic capability negotiation or app simulator. Target the latest app and firmware together.
- Q129–139: Firmware alone has a 100% coverage requirement. No randomized endurance suite, numerical performance gate or mandatory physical release checklist. Simplify where needed rather than rewriting the architecture.

## Evidence still needed

Q29: The configured ESP32 controller and NimBLE host each allow three BLE connections. Two scales and one phone consume all three. This establishes a capacity budget only. Actual connection scheduling, Wi-Fi coexistence and scale accuracy remain unverified on hardware.

Q41: Defer flow-dependent correction until measured results show an improvement over the rolling correction. Keep it outside the current stack.
