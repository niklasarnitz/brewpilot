# Firmware bedienen und konfigurieren

> [!WARNING]
> **Experimentelle Hard- und Software: Nutzung auf eigene Gefahr.**
> In Espressomaschinen drohen lebensgefährliche Stromschläge durch Netzspannung und Verbrühungen durch Dampf unter Druck. Heiße Oberflächen können Verbrennungen verursachen. Nur qualifizierte Fachkräfte dürfen BrewPilot einbauen oder die Maschine verändern. Alle unabhängigen Schutzeinrichtungen müssen funktionsfähig bleiben.
>
> BrewPilot ist ein unabhängiges Open-Source-Projekt. Die Mitwirkenden übernehmen keine freiwillige Garantie und schließen Gewährleistung und Haftung nur im gesetzlich zulässigen Umfang aus. Zwingende gesetzliche Rechte bleiben unberührt.

## Bauen und testen

```sh
./tools/build-firmware.sh  # beide Maschinen, kein Upload
./tools/test-firmware.sh   # Hosttests, C++20-Compiler mit ASan/UBSan erforderlich
```

Maschine über `rancilio-s27` beziehungsweise `la-cimbali-m29-select` wählen.

## WLAN und Home Assistant

WLAN ist ab Werk aus. In der App bei stehender Maschine unter **Wi-Fi & MQTT → Set up**
das 2,4-GHz-WLAN und den MQTT-Broker eintragen (Hostname oder IPv4-Adresse, Port
standardmäßig 1883). Benutzername und Passwort für MQTT sind optional. Die App
überträgt die Daten über eine verschlüsselte BLE-Verbindung. Die Maschine speichert
sie im Flash und verbindet sich nach dem Einschalten selbst. **Forget network**
löscht die gespeicherte Konfiguration und schaltet WLAN aus. Die App liest SSID,
Broker, Port und Benutzername zurück, Passwörter nie. Leer gelassene Passwortfelder
behalten das gespeicherte Passwort.

MQTT läuft **ohne TLS**. Nur in einem vertrauenswürdigen lokalen Netz verwenden.
In Home Assistant die MQTT-Integration mit demselben Broker verbinden und Discovery
mit dem Standardpräfix `homeassistant` aktivieren. Unter dem Bluetooth-Gerätenamen
erscheinen die Maschinen- und Gruppenzustände, Waage, Zielgewichte, Laufzeit und
Rückspülzyklen. Nur die Anzahl der Rückspülzyklen ist einstellbar (1–10).
Änderungen während des Betriebs verwirft die Maschine. Ein Fernstart ist nicht möglich.

Unter `brewpilot/<Gerätename>/` veröffentlicht die Maschine `state` als JSON jede
Sekunde und `availability` als `online` oder `offline` (Retain und Last Will).
`backflush/set` erwartet eine ganze Zahl ohne Retain. Der nächste Status zeigt den
tatsächlich gespeicherten Wert. Bei Verbindungsaufbau sendet die Maschine die
Discovery-Konfigurationen erneut mit Retain.

BLE `6E40000A-B5A3-F393-E0A9-E50E24DCCA9E`: READ liefert `[1, ID, Ergebnis, Verbindung]`.
Ergebnis: 0 gespeichert, 1 beschäftigt, 2 Speicherfehler, 3 ungültig. Verbindung:
0 aus, 1 WLAN-Aufbau, 2 MQTT-Aufbau, 3 online. WRITE mit Antwort sendet pro Paket
`[1, neue ID (1–255), Paketnummer ab 0, bis zu 17 Nutzbytes]`. Dieselbe ID für alle
Pakete verwenden und im letzten Paket Bit 7 der Paketnummer setzen. Nutzdaten:
`[0]` zum Löschen oder `[1, Port low, Port high]` gefolgt von fünf nullterminierten
UTF-8-Feldern: SSID, WLAN-Passwort, Broker, Benutzername und MQTT-Passwort
(maximal 32/63/128/64/128 Bytes ohne Abschlussnull). Auf die ID im READ warten.

Ein Passwortfeld, das nur aus dem Byte 0xFF besteht, behält das gespeicherte
Passwort; die Firmware prüft und speichert die zusammengeführte Konfiguration.
BLE `6E40000B-B5A3-F393-E0A9-E50E24DCCA9E` (READ, verschlüsselt) liefert
`[1, Flags, Port low, Port high]` gefolgt von SSID, Broker und Benutzername,
jeweils nullterminiert. Flags: Bit 0 WLAN-Passwort gesetzt, Bit 1 MQTT-Passwort gesetzt.

## S27: Tasten und LEDs verdrahten

**Nur S27:** Vor dem ersten Betrieb mit der neuen Firmware beide bisherigen
Common-Leitungen von J5.1 (Gruppe) und J5.3 (Tee) abziehen und an Logik-GND
anschließen. J5.1 und J5.3 treiben jetzt LEDs. Diese Ausgänge niemals direkt
mit GND verbinden. Die M29 behält ihre bisherige Matrixverdrahtung.

Die Pinzählung folgt dem [Foto im S27-Tagebuch](https://niklasarnitz.com/rancilio-s27-owners-diary/#pinout-of-the-keypad):
Pin 1 ist die linke dunkelgrüne Ader. Die Farben wiederholen sich nach sechs
Pins. Die Dosistasten sind von vorne links nach rechts nummeriert.

| S27-Pin | Ader | Funktion | BrewPilot | Flex IO | GPIO |
|---:|---|---|---|---:|---:|
| 1 | Dunkelgrün | LED Continuous − | J5.5 | 11 | 14 |
| 2 | Gelb | LED Dosis 4 − | J5.4 | 10 | 13 |
| 3 | Weiß | LED Dosis 3 − | J5.3 | 09 | 19 |
| 4 | Grün | LED Dosis 2 − | J5.2 | 08 | 32 |
| 5 | Schwarz | LED Dosis 1 − | J5.1 | 07 | 33 |
| 6* | Rot | Tasten-Common | J13.1 (GND) | – | – |
| 7* | Dunkelgrün | Taste Dosis 3 | J4.6 | 06 | 25 |
| 8 | Gelb | Taste Dosis 2 | J4.5 | 05 | 26 |
| 9 | Weiß | Taste Dosis 1 | J4.4 | 04 | 27 |
| 10 | Grün | Taste Dosis 4 | J4.1 | 01 | 36 |
| 11 | Schwarz | Taste Continuous | J4.2 | 02 | 12 |
| 12 | Rot | Gemeinsame LED-Anode + | J13.2 (3,3 V) | – | – |
| Tee separat | – | Potentialfreier Taster | J5.6 ↔ GND (J13.1) | 12 | 23 |

**\* Pins 6 und 7 vor dem Anschließen prüfen.** Netzstecker ziehen und das
Keypad von der Steuerung trennen. Dosis 1 halten und Pin 9 gegen 6 und 7
messen. Der Pin, der nur beim Drücken Durchgang zu 9 hat, ist Common und
kommt an GND. Der andere kommt an J4.6. Bei Dosis 3 müssen 6 und 7 schließen.
Passt das nicht, die Belegung vor dem Anschließen neu bestimmen.

Beide Taster-Commons teilen sich Logik-GND. J4.3 bleibt frei. Die LEDs nutzen
das Widerstandsnetzwerk der S27-Tastatur. Vor direktem GPIO-Anschluss die
Strombegrenzung bei 3,3 V prüfen (laut BrewPilot-Schaltplan höchstens 12 mA
je Flex IO). **Keine 5 V an die gemeinsame Anode legen.** LOW schaltet die
jeweilige LED ein, HIGH aus.

Im Leerlauf sind alle LEDs aus. Während eines Bezugs leuchtet die gewählte
Taste bis zum Stopp. Beim Programmieren der Gruppe blinkt Continuous einmal
pro Sekunde, beim Lernbezug leuchtet zusätzlich die gewählte Dosis. Beim
Rückspülen läuft das Licht von Dosis 1 bis Continuous und zurück, auch in den
Pausen. Bei jedem Richtungswechsel bleibt die äußere LED 150 ms länger an.
Ein Durchlauf dauert 1,5 Sekunden. Tee hat keine Gruppen-LED.

## Flowmeter konfigurieren

Jede Maschinenkonfiguration in `src/config/machines/` legt selbst fest, ob
Flowmeter verbaut sind und welche Gruppen es gibt. Für eine Maschine ohne
Flowmeter dort `hasFlowMeters` auf `false` setzen. Per `-D` lässt sich das
nicht übersteuern. Für eine abweichende Ausstattung desselben Modells eine eigene
Konfiguration mit eigenem Maschinen-Makro und PlatformIO-Environment anlegen.

```cpp
// src/config/machines/RancilioS27.h
    .hasFlowMeters = false,
```

`false` deaktiviert die Flowmeter-Interrupts. Fehlende oder ausbleibende
Flowmeter-Impulse lösen keinen eigenen Abbruch aus, unabhängig von dieser Einstellung.
Sie ersetzt keine Volumetrik durch eine Zeitdosierung: Ohne Sensoren Continuous
mit manuellem Stop verwenden. Gespeicherte Impulsdosen können ohne Impulse nicht
automatisch erreicht und neue Impulsdosen nicht gelernt werden. Ein Bezug über
eine bereits gespeicherte Dosistaste muss ohne Impulse manuell gestoppt werden.

Gruppenbezüge haben keine maximale Laufzeit: Dosierungen enden beim Erreichen
der gespeicherten Impulszahl oder durch Continuous; Continuous- und Lernbezüge
enden manuell. Das gilt auch über zwei Minuten hinaus und bei ausbleibenden
Impulsen. Rückspülen bleibt auf fünf Phasen à 10 s mit vier Pausen à 5 s begrenzt.
Normaler Tee behält seine gespeicherte Zeitdosierung.

Die Boilerfüllung hat keine maximale Laufzeit und keine Fehlersperre oder
Quittierung. Sie läuft, solange die Sonde „leer“ meldet, und endet nach einem
„voll“-Sample und der bestehenden Nachfüllverzögerung. Eine dauerhaft „leer“
meldende oder ausgefallene Sonde wird nicht durch einen Füllzeit-Timeout abgefangen.

## Gruppendosis programmieren

1. An einer inaktiven Gruppe Continuous drücken und etwa zwei Sekunden halten.
   Der kurz gestartete Bezug stoppt; **nur diese Gruppe** ist zum Programmieren
   reserviert und wartet auf die Auswahl einer ihrer vier Dosistasten.
2. Continuous loslassen und die gewünschte Dosistaste **derselben Gruppe** drücken.
   Dieser Bezug lernt die Impulszahl und ignoriert die bisher gespeicherte Dosis.
3. Mit Continuous **derselben Gruppe** stoppen und speichern. Die Programmierung
   endet damit. Vor der Dosisauswahl bricht diese Taste den Modus ohne Wasser ab.

Die andere Gruppe arbeitet normal weiter. Ihre Dosistasten wählen keinen
Lernbezug aus, und ihre Continuous-Taste kann die reservierte Gruppe weder
übernehmen noch deren Dosis speichern. Die vier Impuls-Dosiseinstellungen
bleiben gemeinsam: Eine gespeicherte Dosis gilt anschließend für beide Gruppen.

## Tee programmieren

1. **Tee** drücken und etwa zwei Sekunden halten. Ein eventuell laufender
   Teebezug stoppt; Tee ist jetzt zum Programmieren reserviert.
2. Tee loslassen und erneut kurz drücken. Dieser neue Bezug lernt die Dauer
   und ignoriert die bisher gespeicherte Teezeit.
3. Tee erneut drücken, um zu stoppen, die Dauer zu speichern und den Modus zu verlassen.

Das funktioniert auch ohne gespeicherte Teezeit oder wenn diese kürzer als die
Haltezeit ist. Ein Continuous-Hold an einer Gruppe aktiviert keine Teeprogrammierung.

Es kann nur eine Programmiersitzung gleichzeitig geben, auch während der
Dosisauswahl: Ein Hold an einer anderen Gruppe oder an Tee übernimmt keine
bereits reservierte Sitzung. Andere normale Bezüge können weiterhin gestartet
und unabhängig gestoppt werden.

Nullwerte und fehlgeschlagene NVS-Schreibvorgänge ersetzen keine aktive
Einstellung; der Lernbezug endet trotzdem, die Fehlermeldung erscheint auf Serial.
Nach einem Speicherfehler erneut programmieren.

Zum Rückspülen an der S27 im Leerlauf **Dosis 1 und Continuous** drücken.
Die erste Taste gedrückt halten und die zweite innerhalb von 150 ms drücken.
Beide Reihenfolgen funktionieren. Einzeln starten diese Tasten beim Loslassen
oder nach 150 ms. Beim Programmieren und Stoppen gibt es keine Wartezeit.

An der M29 bleibt es bei **Dosis 1 und Dosis 4** derselben Gruppe.
Zum Abbrechen auf beiden Maschinen die Tasten loslassen und Continuous erneut
drücken. Das funktioniert auch in den Rückspülpausen.
