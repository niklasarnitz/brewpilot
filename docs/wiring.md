# Wiring

> [!WARNING]
> **Potentially lethal mains voltage, hot surfaces and pressurized steam.** Only qualified personnel may install BrewPilot or modify the machine. Keep all independent safety devices operational. Read the [safety and liability notice](../README.md) before starting.

[BoardPins.h](../src/config/BoardPins.h) lists the GPIOs of the board. The files in [src/config/machines](../src/config/machines) assign the keypad pins per machine. [pcb/AGENTS.md](../pcb/AGENTS.md) lists the accepted limits of the board.

## Relays and valves

| Wire | Function |
| ---: | --- |
| 1 | Common ground of boiler fill, hot water and pump |
| 2 | Common ground of the groups |
| 3 | Pump, switched |
| 4 | Boiler fill, switched |
| 5 | Hot water (`TEA` in the schematic), switched |
| 6 | Group 2 (right), switched |
| 7 | Group 1 (left), switched |

## Flow meters

The board supplies the flow meters with **3.3 V** and pulls each signal up to 3.3 V. J2 is group 1, J3 is group 2.

| Pin on J2 / J3 | Function | Wire |
| ---: | --- | --- |
| 1 | GND | Yellow, blue |
| 2 | Signal | Red for group 1, white for group 2 |
| 3 | 3.3 V supply | Black, green |

Check the wire colors on your machine before connecting. They come from one two-group cable.

**Do not feed the signal with 5 V.** The ESP32 inputs take 3.3 V, and the clamp diodes on the board don't protect them from 5 V.

## S27 keypad

**J5.1 to J5.5 drive the key LEDs. Never connect them to GND.** Both key commons, group and hot water, go to logic GND.

The pins are counted as in the [photo in the S27 diary](https://niklasarnitz.com/rancilio-s27-owners-diary/#pinout-of-the-keypad): pin 1 is the dark green wire on the left. The colors repeat after six pins. Dose keys are numbered from left to right, seen from the front.

| S27 pin | Wire | Function | BrewPilot | Flex IO | GPIO |
|---:|---|---|---|---:|---:|
| 1 | Dark green | LED Continuous − | J5.5 | 11 | 14 |
| 2 | Yellow | LED dose 4 − | J5.4 | 10 | 13 |
| 3 | White | LED dose 3 − | J5.3 | 09 | 19 |
| 4 | Green | LED dose 2 − | J5.2 | 08 | 32 |
| 5 | Black | LED dose 1 − | J5.1 | 07 | 33 |
| 6* | Red | Key common | J13.1 (GND) | – | – |
| 7* | Dark green | Key dose 3 | J4.6 | 06 | 25 |
| 8 | Yellow | Key dose 2 | J4.5 | 05 | 26 |
| 9 | White | Key dose 1 | J4.4 | 04 | 27 |
| 10 | Green | Key dose 4 | J4.1 | 01 | 36 |
| 11 | Black | Key Continuous | J4.2 | 02 | 12 |
| 12 | Red | Common LED anode + | J13.2 (3.3 V) | – | – |
| Hot water, separate | – | Potential-free key | J5.6 ↔ GND (J13.1) | 12 | 23 |

**\* Check pins 6 and 7 before connecting them.** Unplug the machine and disconnect the keypad from the controller. Hold dose 1 and measure pin 9 against 6 and 7. The pin that connects to 9 only while the key is pressed is the common and goes to GND. The other goes to J4.6. Pressing dose 3 must connect 6 and 7. If it doesn't, work out the pinout again before connecting anything.

J4.3 stays unused. The LEDs rely on the resistor network of the S27 keypad. Check its current limit at 3.3 V before connecting it to the GPIOs: the schematic allows at most 12 mA per flex IO. **Never put 5 V on the common anode.** LOW turns an LED on, HIGH turns it off.

## M29 keypad

The M29 uses a scanned matrix. The pin roles are in [LaCimbaliM29Select.h](../src/config/machines/LaCimbaliM29Select.h).
