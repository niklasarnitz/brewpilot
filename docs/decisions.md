# Decisions

Why BrewPilot works the way the [specification](specification.md) describes, and what it deliberately leaves out.

## Why it works this way

| Topic | Decision and reason |
| --- | --- |
| Warnings don't stop water | Someone is always watching the machine. That allows long shots and filling the boiler during a shot. A long fill or missing pulses only warn. |
| A lost scale doesn't stop a shot | The operator is responsible for stopping. The first fresh reading counts again, without a new tare, even if the scale restarted. A shifted zero can end the shot early or late. Removing the cup is a measured condition and does stop the water. Learning a dose is different: it aborts on a disconnect and after 90 seconds. |
| Continuous never uses the scale | It never starts a scale session, so manual water doesn't depend on a scale. |
| One set of doses for all groups | Both keypads behave the same: one mode, four names, four targets. Corrections per group account for physical differences. A mode change clears the targets instead of converting them. |
| Only weighed doses get an overshoot correction | Volumetric and timed shots get none. For them, only Program by Weight corrects the amount it saves. The correction survives a restart, but a changed target needs new learning. |
| Doses stay in pulses, not milliliters | A tester taught 42 g, got 46 g and read "250 ml". A dose taught by weight keeps its grams and the flow of the second half of that shot. That flow corrects the saved amount and converts later edits in grams. Program by Weight closes 5 % early, at most 2 g. |
| Only weighed shots get a chart | A pulse count rising over time tells the user nothing. The app still stores every sample. The curve runs until the weight settles, so an overshoot shows above the target line. The finished chart stays until the user closes it or the next shot has finished. |
| Shots don't store a dose name | A name is an alias for its key. Old shots show the current name, so nothing has to be stored with them. |
| Usage counts work offline | Cleaning reminders count shots, not days. Broader maintenance calculations belong in the app. |
| Anyone nearby may pair | Encryption protects the traffic but proves no ownership. There are no roles and no confirmation at the machine. |
| The app uses only Bluetooth | A local HTTPS server [needed too much memory](https://github.com/niklasarnitz/brewpilot/issues/112). |
| MQTT verifies TLS against public authorities | No private authorities and no pinning. Plain MQTT needs an explicit choice on a trusted network. A TLS failure never falls back to plain. |
| Home Assistant can request an update | It never installs by itself, and there is no beta channel and no downgrade. Automatic rollback stays essential. Retained commands must never repeat a reset or an update. |
| Long history lives on the phone | That limits flash use on the ESP32. The app shows a gap if it was away for more than the machine's last 20 shots. The diagnostic report is not a configuration backup. |

## What we don't build

- Recipe profiles, modes per key, preinfusion, a flush shortcut (a short programmed dose does that), a programming timeout or lock at the keypad, a keypad factory reset, or hot water without a programmed time.
- Separate detergent and rinse programs. The controller can't tell which agent was used.
- Starting water remotely, stopping ordinary shots remotely, or a cloud service. The app's Cancel stops only a Program by Weight shot. Home Assistant can cancel it only before it starts. Existing Home Assistant or VPN access remains possible.
- A third machine, capabilities negotiated at runtime, or an app simulator. Each machine has its own image. App and firmware are used in their latest versions together.
- A coverage requirement for the app, a randomized endurance suite or numerical performance gates. Firmware alone requires 100% coverage.
- Hardware checks before a release and backwards compatibility. Both become necessary once BrewPilot is used in production. The checks should then cover mainly what the release changes.

## Open

- Bluetooth scheduling with two scales, a phone and Wi-Fi at once, and scale accuracy, are not measured on hardware.
- A correction that depends on the flow rate waits until measurements show that it beats the rolling correction.
