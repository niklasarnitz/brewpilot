# Firmware bedienen und konfigurieren

> [!WARNING]
> **Experimentelle Hard- und Software: Nutzung auf eigene Gefahr.**
> In Espressomaschinen drohen lebensgefährliche Stromschläge durch Netzspannung und Verbrühungen durch Dampf unter Druck. Heiße Oberflächen können Verbrennungen verursachen. Nur qualifizierte Fachkräfte dürfen BrewPilot einbauen oder die Maschine verändern. Alle unabhängigen Schutzeinrichtungen müssen funktionsfähig bleiben.
>
> BrewPilot ist ein unabhängiges Open-Source-Projekt. Die Mitwirkenden übernehmen keine freiwillige Garantie und schließen Gewährleistung und Haftung nur im gesetzlich zulässigen Umfang aus. Zwingende gesetzliche Rechte bleiben unberührt.

## Beziehen und stoppen

Die Maschine nur unter Aufsicht betreiben. Wasser direkt an der Maschine starten
und stoppen, auch ohne Handy, WLAN oder MQTT. Nach einem Neustart setzt die
Maschine keinen Bezug fort. Gehaltene Tasten erst loslassen und dann neu drücken.

**Continuous** startet an der freien Gruppe einen Dauerbezug ohne Zeitlimit.
Zum Stoppen **Continuous (STOP) an derselben Gruppe neu drücken**, auch wenn
eine Dosistaste den Bezug gestartet hat. Die anderen Dosistasten stoppen einen
laufenden Bezug nicht. Manueller Dauerbezug braucht keine Waage und erfasst
auch bei verbundener Waage kein Bezugsgewicht. Eine ausdrücklich vorbereitete
[Kalibrierung](#dosen-und-flowmeter-kalibrierung) ist ein eigener Ablauf.
Im Gewichtsmodus bleibt auch beim Halten von Continuous der Dauerbezug aktiv.
Bei [Waagenausfall](#bezug-mit-bluetooth-waage) kann auch eine Gewichtsdosis
ohne Zeitlimit weiterlaufen. Dann sofort an derselben Gruppe stoppen.

Beide Gruppen teilen sich vier Dosiseinstellungen. Eine unbelegte Dosistaste
öffnet im normalen Betrieb kein Ventil. Tee läuft für die gespeicherte Zeit und
lässt sich mit einem weiteren Druck auf **Tee** vorher stoppen. Ohne gespeicherte
Zeit gibt die Teetaste im normalen Betrieb kein Wasser aus.

## Einstellungen nach einem Update

Beim ersten Start mit dem gemeinsamen Dosisformat übernimmt die Firmware den
aktiven Modus und seine vier Ziele: Gewichte in **Brew by weight**, sonst Impulse.
Der frühere Waagenmodus 2 wird zu **Volumetric**. Unbelegte Tasten bleiben frei. Ein Update
ohne Löschen des Einstellungsbereichs erhält Teedauer, Kalibrierung, Kopplungen,
Netzwerkeinstellungen und Bezugsverlauf. Eine gültige alte Rückspülzykluszahl
wird übernommen. Neue Nutzungs- und Reinigungszähler beginnen bei null.

Die alte Waagenkonfiguration enthält keine feste Zuordnung. Ohne gespeicherte
Zuordnung sind Gewichtsbezug, Gewichtsprogrammierung und Kalibrierung nicht
verfügbar; Continuous bleibt nutzbar. Die Waage unter **Settings → Scale assignment**
zuweisen. Sind die Dosiseinstellungen nicht lesbar, bleiben die Dosistasten
gesperrt und Continuous bleibt nutzbar. Ist der Speicher nur vorübergehend nicht
verfügbar, die Maschine im Leerlauf erneut lesen lassen. Einen beschädigten
Datensatz unter **Doses & hot water → Replace dose settings** ausdrücklich ersetzen.

Ein Update ist kein Moduswechsel. In der App unter **Doses & hot water** den
neuen Modus auswählen und **Change mode** bestätigen. Ein Wechsel löscht alle
vier Ziele und ihre Nachlaufkorrekturen gemeinsam. Namen und Zähler bleiben
erhalten. Nach einem Rollback auf Firmware mit dem alten Dosisformat können
die alten Ziele wieder gelten. Änderungen an den beiden Formaten werden nicht
zusammengeführt. WLAN ohne Broker und MQTT mit TLS brauchen eine Firmware, die
das jeweilige Netzwerkformat lesen kann.

## Bauen und testen

```sh
./tools/build-firmware.sh  # beide Maschinen, kein Upload
./tools/test-firmware.sh   # Hosttests, C++20-Compiler mit ASan/UBSan und mbedTLS-Entwicklungsdateien erforderlich
```

Maschine über `rancilio-s27` beziehungsweise `la-cimbali-m29-select` wählen.
Jeder Build schreibt neben `firmware.bin` die Signatur `firmware.bin.sig`
(siehe [Signierte Images](#signierte-images)). Die Hosttests brauchen mbedTLS
3.x oder 2.28 (`brew install mbedtls@3`, `apt install libmbedtls-dev`, sonst
`MBEDTLS_PREFIX` auf das Installationsverzeichnis setzen), cJSON (`brew install
cjson`, `apt install libcjson-dev`, sonst `CJSON_PREFIX` setzen) und `openssl`.

Für ein Firmware-Release auf GitHub einen Release mit dem Tag `fw-vX.Y.Z`
veröffentlichen. GitHub Actions baut alle PlatformIO-Umgebungen und hängt pro
Maschine und Platinenrevision eine OTA-Datei und ihre Signatur an, zum Beispiel
`BrewPilot-rancilio-s27-pcb-0.3-fw-v1.2.0.bin` und
`BrewPilot-rancilio-s27-pcb-0.3-fw-v1.2.0.bin.sig`. Ohne das Secret
`FIRMWARE_SIGNING_KEY` bricht das Release ab. Für eine neue Platinenrevision
in `platformio.ini` je Maschine eine eigene Umgebung ergänzen. Die bisherigen
Umgebungen behalten ihre Revision. PCB-Releases wie `v0.3` lösen keinen Build aus.

## Live-Log und Status über Bluetooth LE

USB und BLE zeigen zuerst das Subsystem und dann den Namen des FreeRTOS-Tasks,
zum Beispiel `[HW] [loopTask] Group 1: left single` oder `[WIFI] [network] Connected`.

Jede Firmware sendet Log und Status über Bluetooth LE. Im Scan erscheinen die
Maschinen als
`BrewPilot-S27-XXXXXXXXXXXX` bzw. `BrewPilot-M29-XXXXXXXXXXXX` (Werks-MAC
des ESP32, zwölf große Hexziffern ohne Trennzeichen).
Nach dem Flashen auf dem Mac `./tools/ble-monitor.py` starten (benötigt `uv`)
und Terminal den Bluetooth-Zugriff erlauben. Das Skript verbindet sich mit der
ersten gefundenen Maschine und sucht nach einem Neustart erneut. Mit Ctrl+C
trennen, bevor ein Handy die Verbindung übernimmt.
Auf dem Handy in nRF Connect für das Log die Benachrichtigungen für
Nordic UART TX (`6E400003-B5A3-F393-E0A9-E50E24DCCA9E`) einschalten.

Ab Protokoll 3 bleibt ohne Kopplung nur die Geräteinformation lesbar. Status,
Logs und Einstellungen erfordern eine verschlüsselte Verbindung. Zum Lesen
des Logs bei Bedarf zuerst den geschützten Status lesen und koppeln.
Fragt das Handy nach einem Update bei jeder Änderung erneut nach der Kopplung,
das Gerät in den Bluetooth-Einstellungen des Handys entfernen und neu koppeln
([Kopplung](#kopplung)).
Es gibt keinen Fernstart und keinen Logverlauf. Nach den Startmeldungen gibt
ein eigener Task die USB-Zeilen aus. Ist der jeweilige Puffer voll, verwirft die
Firmware neue BLE- oder USB-Zeilen, damit ein Stopp nicht auf die Ausgabe wartet.

### Kopplung

Die Maschine koppelt per LE Secure Connections (ECDH) mit Bonding und ohne PIN:
Das Handy muss weder eine Taste an der Maschine drücken noch einen Code eingeben
(„Just Works“, `NoInputNoOutput`, ohne MITM-Schutz). Die Maschine speichert die Schlüssel
im Flash, ein bereits gekoppeltes Handy verbindet sich danach
sofort verschlüsselt. Sie hält bis zu drei Kopplungen und ersetzt
beim vierten Handy die älteste. Kann ein Handy kein Secure Connections, koppelt
sie mit Legacy Pairing, denn „nur Secure Connections“ ist nicht eingestellt. Das Verfahren verschlüsselt die Verbindung, prüft
aber nicht, welches Gerät koppelt: Jedes Handy in Reichweite kann koppeln und
dann Einstellungen ändern. Firmware-Updates schützt zusätzlich die
[Signatur](#signierte-images).

### Statusprotokoll v1

Im selben Nordic UART Service (`6E400001-B5A3-F393-E0A9-E50E24DCCA9E`)
liefert `6E400004-B5A3-F393-E0A9-E50E24DCCA9E` den Status unabhängig vom Log
per READ und NOTIFY (etwa alle 250 ms). Ein Paket enthält genau 20 Bytes,
alle Zahlen ohne Vorzeichen, mehrbyteige Werte in Little-Endian.

| Offset | Typ | Inhalt |
| --- | --- | --- |
| 0 | u8 | Version 1 |
| 1 | u8 | Bits 0–7: Kessel füllt, Pumpe angefordert, Tee läuft, Bezug Gruppe 1, Bezug Gruppe 2, Gruppe 1 vorhanden, Gruppe 2 vorhanden, Flowmeter vorhanden |
| 2, 3 | je u8 | Aktive Taste Gruppe 1 bzw. 2: 0 links einfach, 1 links doppelt, 2 rechts einfach, 3 rechts doppelt, 4 Dauerbezug, 5 Dauerbezug gehalten, 6 Rückspülen (auch in Pausen), 7 keine |
| 4 | u8 | Bits 0–4: Programmierziel (0 keines, 1 Gruppe 1, 2 Gruppe 2, 3 Tee); Bits 5–7: kein Durchfluss Gruppe 1, kein Durchfluss Gruppe 2, Kesselfüllung dauert zu lange |
| 5, 6 | je u8 | Rückspülzyklus Gruppe 1 bzw. 2: 1–10 einschließlich anschließender Pause, sonst 0 |
| 7 | u8 | Modell: 1 S27, 2 M29 |
| 8, 10 | je u16 | Impulse seit Bezugsbeginn und Ziel für Gruppe 1 |
| 12, 14 | je u16 | Impulse seit Bezugsbeginn und Ziel für Gruppe 2 |
| 16 | u32 | Sekunden seit dem Start |

Status v1 zeigt bei längeren Rückspülprogrammen ab Zyklus 10 weiterhin 10.
Status v2 (`6E400012-B5A3-F393-E0A9-E50E24DCCA9E`) meldet die tatsächliche
Zyklusnummer je Gruppe, auch über 10; siehe [Maschinenprotokoll](machine-protocol.md).
Impulswerte sind auf 65535 begrenzt. Im Leerlauf und beim Rückspülen sind
beide Werte 0. Bei Dauerbezug und beim Einlernen ist das Ziel 0.

`6E400005-B5A3-F393-E0A9-E50E24DCCA9E` liefert per READ als JSON, wofür die
Firmware gebaut wurde, etwa
`{"protocol":3,"machine":"rancilio-s27","pcb":"0.3","firmware":"v1.2.0","id":"0001ABCDEF23","networkModes":true}`.
`protocol` ist die Version der BLE-Schnittstelle, `pcb` die Platinenrevision
aus `platformio.ini` und `firmware` die Version aus dem letzten Firmware-Tag
`fw-vX.Y.Z` (ohne `fw-`), sonst der Commit. Tags wie `v0.3` bezeichnen
Platinenrevisionen und zählen nicht.

`id` ist die unveränderliche Werks-ID: die sechs Bytes der eFuse-MAC in
Werksreihenfolge, als zwölf große Hexzeichen ohne Trennzeichen und mit führenden
Nullen. Sie bleibt bei einer Namensänderung gleich. Ältere Firmware kann das Feld auslassen.

Protokoll 1 ist die erste Schnittstelle. Protokoll 2 umfasst den
Programmiervorgang per App (Statusbyte 5 und Befehle mit Version 2 unter
[Bezug mit Bluetooth-Waage](#bezug-mit-bluetooth-waage)), die Charakteristiken
für [Dosen und Flowmeter-Kalibrierung](#dosen-und-flowmeter-kalibrierung) und den
[Bezugsverlauf](#bezugsverlauf), die signierte Update-Anfrage (Befehl 3, siehe
[Update-Protokoll](#update-protokoll)) und das Update-Ergebnis 11 „falsche
Signatur“. [Protokoll 3](machine-protocol.md) ergänzt Maschinenbefehle und
verlangt eine verschlüsselte Verbindung für alle Daten außer der Geräteinformation.
Die App liest
`protocol` beim Verbinden. Meldet die Maschine ein neueres Protokoll, als die
App kennt, bittet die App, die App zu aktualisieren. Meldet sie ein älteres,
bietet die App das Firmware-Update an.

### Anzahl der Rückspülzyklen einstellen

`6E400006-B5A3-F393-E0A9-E50E24DCCA9E` im selben Service gilt für beide Gruppen.
Alle Felder sind einzelne Bytes ohne Vorzeichen. Die bisherige Schnittstelle
liest und schreibt nur die Zykluszahl (1–10), siehe [Rückspülen](#rückspülen).
Ist in den vollständigen Reinigungseinstellungen mehr als 10 gespeichert, zeigt
READ nur 10 an, ohne den Wert zu ändern. Ein ausdrückliches WRITE mit 10 ersetzt
den gespeicherten Wert durch 10.

1. READ liefert `[1, requestId, committedCount, result]`, beim Start `[1, 0, Anzahl, 0]`.
2. Verschlüsseltes WRITE **mit Antwort**: genau `[1, requestId, count]`.
   Eine ID von 1 bis 255 wählen, die sich von der zuletzt gelesenen unterscheidet.
   `count` muss zwischen 1 und 10 liegen. Die Schreibantwort bestätigt nur den Empfang.
3. READ wiederholen, bis die ID übereinstimmt. Erst dann die nächste Änderung senden.
   `committedCount` ist die gültige Anzahl, auf 10 begrenzt, auch bei Fehlern. `result`: 0 gespeichert
   oder Anfangswert, 1 belegt, 2 Speicherfehler, 3 ungültige Anfrage (ohne ID: 0).

Bei Kesselfüllung, Tee, Gruppenbezug oder laufender Rückspülung einschließlich
Pausen lehnt die Firmware die Änderung ab. Für einen neuen Versuch eine neue ID
verwenden. Die letzte ID wird nicht erneut ausgeführt. Beim Trennen verfällt
eine noch nicht vom Arduino-Loop übernommene Anfrage. Ein bereits laufender
Speichervorgang kann noch abschließen. Nach dem Verbinden erneut lesen.

### Bezug mit Bluetooth-Waage

Unter **Scale assignment** Marke, BLE-Adresse und Adresstyp der Waage eintragen.
Der ESP32 verbindet sich auch nach Neustart nur mit zugewiesenen Waagen. Die
Waage auf Gramm stellen und andere Verbindungen zu ihr trennen. Acaia muss die
Einheit Gramm per BLE bestätigen.

* **Volumetric (0):** Werkseinstellung. Die Dosistaste stoppt nach der gespeicherten
  Zahl von Flowmeter-Impulsen. Die Waage bleibt außer beim Programmieren nach
  Gewicht oder bei der Kalibrierung getrennt.
* **Timed:** Die Dosistaste stoppt nach der gespeicherten Ventilöffnungszeit.
  Dafür sind keine Flowmeter-Impulse nötig. Die Ziele werden in Millisekunden eingestellt.
* **Brew by weight (1):** Tasse aufstellen, auf aktuelle Messwerte warten und
  die Dosistaste drücken. Ohne bereite Waage startet keine Gewichtsdosis.
* **Program by weight:** In **Volumetric** oder, mit unterstützter Firmware, **Timed**
  die App per Bluetooth verbinden. Unter **Scale assignment → Program by weight** das Zielgewicht
  eingeben und **Arm** drücken. Alternativ in Home Assistant das Zielgewicht unter
  **Arm Program by Weight** einstellen. Die Tasse auf die Waage der gewünschten
  Gruppe stellen und dort die Dosistaste drücken. Sind zwei Waagen zugewiesen,
  kann nur eine Gruppe mit eigener bereiter Waage den Lernbezug starten.
  Zeigt die App **Ready**, ist mindestens eine Waage bereit. Ist nur die
  primäre Waage bereit, Gruppe 1 verwenden; ist nur die zweite bereit, Gruppe 2.
  Solange keine Freigabe aktiv ist, gilt die normale Tastenfunktion. Nach zwei
  Minuten ohne Start verfällt die Freigabe. Continuous übernimmt das Ziel nicht.
  Vor Beginn lässt sich die Freigabe in der App oder in Home Assistant aufheben.
  Während des Lernbezugs stoppt **Cancel** in der Bluetooth-App oder
  **Continuous (STOP)** an der laufenden Gruppe den Wasserlauf, ohne die Dosis
  zu ändern. Andere Bezüge laufen weiter. Home Assistant kann den laufenden
  Lernbezug nicht stoppen. Sobald das Ziel erreicht ist, lässt sich der Vorgang
  nicht mehr abbrechen. Die Tasse bis zur Speicherbestätigung stehen lassen
  und die Waage nicht berühren. Die Gruppe ignoriert weitere Tastendrücke,
  bis der Vorgang abgeschlossen ist. Gespeichert wird erst, wenn alle
  Wasserausgänge geschlossen sind.
  * **Volumetric** speichert Impulse. Der ESP32 zieht das Mehrgewicht vom Gewicht beim
    Stopp ab und schätzt die Impulszahl zwischen den benachbarten Messpunkten.
    Erreicht der Spitzenwert einer Messserie das Ziel, gilt die Impulszahl dieses
    Durchlaufs. Fehlen passende Messpunkte oder ergeben sich weniger als zwei
    Impulse, bleibt die alte Dosis.
  * **Timed** speichert die tatsächliche Ventilöffnungszeit in Millisekunden.
    Tara und Wartezeit nach dem Schließen zählen nicht. Nachtröpfeln verkürzt
    die Zeit nicht; bei späteren Bezügen kann das Endgewicht also abweichen.

Nachtröpfeln oder ein leichter Stoß gegen die Waage kann die Auswertung
verzögern. Bei Verbindungsverlust oder unplausiblen Werten bleibt die alte
Dosis erhalten, etwa wenn die Tasse abgenommen wird oder der Messwert mehr
als 5 g über dem Ziel liegt. Sind die Werte nach fünf Sekunden noch in
Bewegung, aber weiterhin plausibel und frisch, verwendet die Firmware den
letzten Messwert. In Timed dient er nur zur Prüfung; die Ventilzeit steht
seit dem Schließen fest.

Der ESP32 sendet den Tara-Befehl auch bei bereits genullter Waage oder negativem
Gewicht. Vor dem Bezug gilt ein negatives Gewicht nicht als Verbindungsverlust. Das Ventil
öffnet erst, wenn neue Messwerte nach dem Befehl für mindestens 100 ms
zwischen −0,3 und +0,3 g liegen. Erst danach stoppt ein Messwert unter −2 g
(Tasse abgenommen) das Wasser sofort. Eine leere Waage lässt sich dabei nicht
von einer bereits tarierten Tasse unterscheiden.
Ohne stabile Null bricht der Versuch nach spätestens drei Sekunden ab.
STOP funktioniert schon während der Tara.

Für die Nachlaufkorrektur die Tasse nach dem automatischen Stopp noch etwa
zwei Sekunden stehen lassen. Der ESP32 wartet mindestens 1,5 Sekunden auf ein
für 0,5 Sekunden auf ±0,2 g konstantes Endgewicht, höchstens fünf Sekunden lang.
Nur **Brew by weight** lernt eine Korrektur je Gruppe und Taste aus bis zu fünf
gültigen Messungen. Die Korrektur beträgt höchstens 5 g und höchstens ein Viertel
des Ziels. Gespeicherte Korrekturen überstehen einen Neustart. Eine Zieländerung
setzt die Korrektur der Taste für beide Gruppen zurück.

An der M29 teilen sich beide Gruppen die primäre Waage, solange keine zweite
zugewiesen ist. Damit kann immer nur eine Gruppe nach Gewicht beziehen. Mit
zweiter Waage nutzt Gruppe 2 diese und beide Gruppen können gleichzeitig nach
Gewicht beziehen. Wasser fließt erst nach einem stabilen Nullwert. Fällt die
Waage davor aus, bleibt das Ventil zu. Bei einem laufenden normalen Gewichtsbezug fließt
das Wasser bei Verbindungsverlust oder veralteten Messwerten ohne Zeitlimit weiter.
**Bezug beaufsichtigen. Fällt die Waage aus oder stimmt das Gewicht nicht,
Continuous (STOP) an der laufenden Gruppe neu drücken. Nicht auf die
Wiederverbindung warten.**

Nach fünf Sekunden ohne Messwert sucht der ESP32 erneut nach der zugewiesenen
Waage. Er tariert den laufenden Bezug nicht erneut. Der erste aktuelle Messwert
zählt auch nach einem Neustart der Waage. Erreicht er das korrigierte Ziel,
stoppt der Bezug sofort. Ein veränderter Nullpunkt kann den Bezug zu früh oder
zu spät stoppen. Ein Messwert unter −2 g stoppt den Bezug
mit Warnung. Nach einem Stopp öffnet das Ventil bei späteren Messwerten nicht
wieder. Der ESP32 lernt nach einem Messausfall keine Nachlaufkorrektur.
Gewichtsprogrammierung und Kalibrierung brechen dagegen bei Messausfall oder
nach 90 Sekunden Wasserlauf ab und behalten die bisherigen Einstellungen.

`6E400007-B5A3-F393-E0A9-E50E24DCCA9E` liefert per READ und NOTIFY (4 Hz)
18 Bytes, mehrbyteige Werte in Little-Endian:

| Offset | Typ | Inhalt |
| --- | --- | --- |
| 0–3 | je u8 | Version 2, Anfrage-ID, Ergebnis wie bei Rückspülzyklen, Modus (0 volumetrisch, 1 nach Gewicht, 2 zeitgesteuert) |
| 4 | u8 | 0 aus, 1 Suche, 2 Verbindungsaufbau, 3 Messwert aktuell, 4 Messwert veraltet |
| 5 | u8 | Programmiervorgang: 0 keiner, 1 Waage verbinden, 2 Ziel gesetzt, 3 Bezug läuft, 4 speichert, 5 gespeichert, 6 nicht gespeichert |
| 6–13 | 4 × u16 | Ziele in 0,1 g in der Reihenfolge der Tastencodes 0–3; 0 wenn nicht gesetzt oder wenn der Modus nicht nach Gewicht dosiert |
| 14–17 | i32 | Messwert der Waage in 0,1 g, nur bei Status 3 gültig |

Die optionale Charakteristik `6E40000E-B5A3-F393-E0A9-E50E24DCCA9E` liefert
per READ und NOTIFY (4 Hz) dieselben 18 Bytes mit zwei zusätzlichen Angaben
aus demselben Messzeitpunkt (insgesamt 20 Bytes):

| Offset | Typ | Inhalt |
| --- | --- | --- |
| 18 | u8 | Gruppe, die die Waage belegt: 0 keine, 1 oder 2 |
| 19 | u8 | Phase: 0 frei, 1 tariert, 2 Bezug läuft, 3 wartet bei geschlossenem Ventil auf stabiles Gewicht |

Gruppe und Phase sind nur gemeinsam 0. Die App zeichnet das Gewicht nur für
die angegebene Gruppe in Phase 2 auf. Ohne diese Charakteristik liest sie
weiterhin `6E400007-…` und lässt bei gleichzeitigen Bezügen nicht eindeutig
zuordenbare Messwerte aus. Alle Schreibbefehle gehen an `6E400007-…`.

Änderungen über Home Assistant lassen die BLE-Anfrage-ID unverändert, auch
vor dem ersten BLE-Befehl (ID 0). Ändern sich ID, Modus oder Ziele in einer
Benachrichtigung, bestätigt die App alle drei per READ, bevor sie den neuen
Stand übernimmt. So überschreiben verspätete Pakete keine Einstellungen.

Verschlüsseltes WRITE mit Antwort: `[1, neue ID (1–255), Modus, vier Ziele wie oben]`
(11 Bytes, je Ziel 10–1000). Im Leerlauf außerhalb der Programmierung kann
der Befehl Ziele im aktiven Gewichtsmodus ändern. Er wechselt den Modus nicht.
Vor der nächsten Änderung auf die passende ID im Status warten und das Ergebnis
prüfen. Die IDs müssen nicht fortlaufend sein. Die Firmware ignoriert Pakete mit
falscher Länge oder ID 0. Sie überschreiben weder offene Anfragen noch die
letzte Bestätigung.

Den Programmiervorgang steuert dasselbe WRITE mit Version 2:
`[2, neue ID, Befehl, Ziel low, Ziel high, 6 × 0]`. Befehl 0 bricht ab, 1
verbindet die Waage, 2 setzt das Ziel in 0,1 g (10–1000, nur nach 1). Befehle
gelten auch bei laufender Kesselfüllung oder einem normalen Impulsbezug.
Während eines Gewichtsbezugs, einer anderen Programmierung oder eines Updates
lehnt die Firmware das Öffnen und Setzen mit Ergebnis 1 ab. Hat der
Bezug das Ziel erreicht, lehnt die Firmware auch den Abbruch mit Ergebnis 1 ab
und speichert die neue Dosis.

### Dosen und Flowmeter-Kalibrierung

`6E40000C-B5A3-F393-E0A9-E50E24DCCA9E` im selben Service (READ, NOTIFY etwa alle
250 ms, WRITE verschlüsselt mit Antwort) enthält die vier Impulsdosen und die
Flowmeter-Kalibrierung. Die Dosen sind für beide Gruppen gemeinsam. Alle Zahlen
sind Little-Endian.

READ und NOTIFY liefern 17 Bytes, bei Dosen über 65535 Impulsen 25 Bytes:

| Offset | Typ | Inhalt |
| --- | --- | --- |
| 0 | u8 | Version 1 (17 Bytes) oder 2 (25 Bytes) |
| 1, 2 | je u8 | ID der letzten Anfrage (beim Start 0) und Ergebnis: 0 gespeichert, 1 belegt, 2 Speicherfehler, 3 ungültige Anfrage. Nur eine Anfrage der App ändert beide |
| 3 | u8 | Kalibrierung: 0 aus, 1 bereit, 2 läuft, 3 wartet auf stabiles Gewicht, 4 gespeichert, 5 fehlgeschlagen |
| 4 | u8 | Gruppe (1 oder 2), die kalibriert wird; 0 im Zustand „aus“ |
| 5–12 | 4 × u16 | Untere 16 Bit der Dosen in Impulsen in der Reihenfolge der Tastencodes 0–3 (links einfach, links doppelt, rechts einfach, rechts doppelt) |
| 13–16 | 2 × u16 | Impulse pro Liter von Gruppe 1 und Gruppe 2, 0 ohne Kalibrierung |
| 17–24 | 4 × u16 | Nur Version 2: obere 16 Bit der Dosen in derselben Reihenfolge |

WRITE mit Antwort, nur mit ID von 1 bis 255 (ID 0 und Pakete falscher Länge ignoriert die Firmware):

* `[1, ID, 4 × u16]` (10 Bytes) oder `[3, ID, 4 × u32]` (18 Bytes) setzt die
  Dosen als positive Impulszahlen. Eine 0 lässt eine unbelegte Taste frei.
  Sie darf keine gespeicherte oder unlesbare Dosis ersetzen. Mindestens eine
  Taste muss belegt sein.
  Im aktiven Modus Volumetric speichert die Firmware alle vier Werte zusammen.
  Ein Wert außerhalb des Bereichs ergibt Ergebnis 3, ohne etwas zu speichern.
* `[2, ID, Befehl, Gruppe]` (4 Bytes): Befehl 0 bricht nur die Kalibrierung der
  angegebenen Gruppe ab. Gruppe 0 kann nur eine Freigabe vor dem Start
  aufheben. Befehl 1 bereitet die Kalibrierung für Gruppe 1 oder 2 vor. Andere
  Befehle und das Vorbereiten einer Gruppe ohne Flowmeter ergeben Ergebnis 3.

Änderungen und Kalibrierstart lehnt die Firmware mit Ergebnis 1 ab, solange der Kessel
füllt, Tee oder ein Gruppenbezug läuft, gerade rückgespült, programmiert oder
aktualisiert wird. Der Kalibrierstart zusätzlich, solange ein Gewichtsbezug oder die
Programmierung nach Gewicht die Waage belegt.

Kalibrieren: Waage verbinden, Tasse aufstellen, Befehl 1 senden und an der
bereiten Gruppe **Continuous** neu drücken (die Waage tariert wie bei jedem Gewichtsbezug).
War die Taste schon gedrückt, zuerst vollständig loslassen.
**Cancel** in der Bluetooth-App oder **Continuous (STOP)** an der Gruppe stoppt
nur den Kalibrierlauf. Die bisherige Kalibrierung bleibt erhalten.
Home Assistant kann die laufende Kalibrierung nicht stoppen.
Bei 200 g schließt das Ventil. Danach zählt nur noch das Gewicht, keine weiteren
Impulse. Nach stabilem Gewicht speichert die Firmware
`Impulse × 10000 / Gewicht in 0,1 g` als Impulse pro Liter (1 g zählt als 1 ml); Zustand
4 bestätigt das. Zustand 5 meldet den Fehler: kein Start innerhalb von 120 Sekunden,
90 Sekunden Wasserlauf ohne Abschluss, Verbindungsverlust der Waage, Befehl 0 während des Bezugs, weniger als zwei Impulse bis zum Stopp, ein Ergebnis über 65535
Impulse pro Liter. Befehl 0 vor dem Bezug setzt auf Zustand 0 zurück, nach dem
Schließen bei 200 g lehnt die Firmware ihn mit Ergebnis 1 ab. Dosen und
Kalibrierung speichert die Firmware erst, wenn alle Wasserventile geschlossen sind. Bis
die Kalibrierung gespeichert ist, ignoriert die kalibrierte Gruppe jede Taste wie
nach der Programmierung nach Gewicht.

### Bezugsverlauf

`6E40000D-B5A3-F393-E0A9-E50E24DCCA9E` liefert die letzten 20 Bezüge beider
Gruppen. Die Firmware speichert sie im Flash, sie überstehen also einen Neustart.
READ, NOTIFY und WRITE erfordern ab Protokoll 3 eine verschlüsselte Verbindung.
Die App synchronisiert über [Protokoll 3](machine-protocol.md) und behält Bezüge
und erfasste Kurven auf dem Handy. Fehlende Messpunkte lassen sich aus einer
Bezugszusammenfassung nicht nachträglich ergänzen. Der Verlauf enthält
Gruppenbezüge ab fünf Sekunden. Rückspülen, Kalibrierung und Tee fehlen.
Lernbezüge sind mit Bit 1 der Flags markiert.

Für die ältere BLE-Schnittstelle zuerst WRITE `[1, Zähler u32]` (5 Bytes):
der Zähler ist die Nummer des letzten bekannten Bezugs; beim Verbinden gilt 0.
Danach READ:
höchstens acht Bezüge mit einer Nummer über dem Zähler, vom ältesten zum neuesten
(was die 20 Plätze schon überschrieben haben, fehlt). WRITE und READ wiederholen,
bis `Anzahl` unter acht liegt. Das Paket besteht aus dem Kopf und `Anzahl` Datensätzen zu je 30 Bytes:

| Kopf | Typ | Inhalt |
| --- | --- | --- |
| 0 | u8 | Version 1 |
| 1 | u16 | Startzähler: Neustarts, die diese Maschine gezählt hat |
| 3 | u32 | Nummer des neuesten Bezugs, 0 ohne Bezug |
| 7 | u8 | Anzahl der Datensätze im Paket |

| Datensatz | Typ | Inhalt |
| --- | --- | --- |
| 0 | u32 | Nummer des Bezugs, ab 1 und fortlaufend |
| 4 | u32 | Unix-Zeit des Bezugsendes, 0 ohne Uhrzeit (die Uhr stellt SNTP nach dem WLAN-Aufbau) |
| 8 | u16 | Startzähler beim Bezug |
| 10 | u32 | Sekunden seit dem Start beim Bezugsende |
| 14, 15 | je u8 | Gruppe 1 oder 2, Taste (Codes wie im Status) |
| 16 | u8 | Ausgang: 0 Ziel erreicht, 1 gestoppt, 2 abgebrochen |
| 17 | u8 | Bit 0: Bezug nach Gewicht, Bit 1: Lernbezug |
| 18, 20, 22, 24 | je u16 | Dauer in 0,1 s ab dem ersten Wasser, Impulse, Zielimpulse (0 beim Lernen), Zielgewicht in 0,1 g (nur nach Gewicht) |
| 26 | i16 | Endgewicht in 0,1 g, −32768 unbekannt (nur bei Bezug nach Gewicht) |
| 28 | i16 | Nachlaufkorrektur in 0,1 g (nur nach Gewicht) |

Bei NOTIFY sendet die Firmware nur den Kopf (8 Bytes), sobald sich die Nummer des
neuesten Bezugs ändert; die Datensätze liest die App danach. Ein Bezug erscheint erst,
wenn die Waage mit ihm fertig ist. Sobald alle Wasserventile geschlossen sind, schreibt
die Firmware pro Schleifendurchlauf höchstens einen Bezug ins Flash. Bis dahin liegen
die Bezüge nur im RAM. Kann die Firmware den Speicher beim Start nicht öffnen, puffert
sie die letzten 20 Bezüge in Abschlussreihenfolge und vergibt erst nach erfolgreichem
Einlesen neue Nummern. Nach einem Öffnungs- oder Schreibfehler
versucht es die Firmware frühestens fünf Sekunden später erneut, solange der
Eintrag noch zu den letzten 20 Bezügen gehört. Eine Nummer ohne Datensatz
überspringt das Paket.

## WLAN und Home Assistant

WLAN ist ab Werk aus. In der App bei stehender Maschine unter **Wi-Fi & MQTT**
das 2,4-GHz-WLAN und bei Bedarf den MQTT-Broker eintragen (Hostname oder IPv4-Adresse,
Standardport 1883 ohne TLS bzw. 8883 mit TLS). Benutzername und Passwort für MQTT sind optional. Die App
überträgt die Daten über eine verschlüsselte BLE-Verbindung. Die Maschine speichert
sie im Flash und verbindet sich nach dem Einschalten selbst. **Forget network**
löscht die gespeicherte Konfiguration und schaltet WLAN aus. Die App liest SSID,
Broker, Port und Benutzername zurück, Passwörter nie. Ein gespeichertes Passwort
bleibt nur für dieselbe SSID bzw. denselben Broker-Host, Port und Benutzernamen erhalten.

Für den App-Zugriff im lokalen WLAN die Maschine einmal per Bluetooth koppeln.
Die App bevorzugt danach lokales WLAN und wechselt bei Bedarf zurück zu Bluetooth.
Ist eine gespeicherte Maschine nicht auffindbar, lässt sich ihre IP-Adresse
über **Connect by IP address** eingeben. Der App-Zugriff braucht keinen MQTT-Broker.
Über WLAN immer nur ein Handy gleichzeitig zum Bedienen verwenden. Die Maschine
hat eine gemeinsame LAN-Befehlssitzung; ein zweites Handy kann die erste ablösen.
Bei HTTP `503` oder `Duplicate` den betroffenen Wert neu lesen, bevor man erneut schreibt.

Auf neuer Firmware schaltet **Use MQTT** den Broker ein oder aus. **Require TLS**
prüft die Broker-Adresse gegen das Zertifikat, die Zertifikatskette gegen das
integrierte CA-Bundle und die Gültigkeitsdaten gegen die per SNTP gesetzte Uhr.
Private CAs werden nicht unterstützt. Schlägt die Prüfung fehl, zeigt die App
den Grund an und MQTT bleibt offline. MQTT ohne TLS nur in einem
vertrauenswürdigen lokalen Netz verwenden. Beim Wechsel von TLS zu unverschlüsseltem
MQTT muss ein benötigtes MQTT-Passwort neu eingegeben werden. Die Bedientasten
funktionieren auch ohne WLAN und Broker.
In Home Assistant die MQTT-Integration mit demselben Broker verbinden und Discovery
mit dem Standardpräfix `homeassistant` aktivieren. **Machine display name** ändert
den HA-Anzeigenamen dauerhaft; ein leeres Feld stellt den Werksnamen wieder her.
MQTT-ID, Themen und Entitäts-IDs leiten sich weiter von der Hardware ab. Home Assistant
zeigt Maschinenzustand, den letzten Bezug, Dosennamen, Nutzung und Reinigungswarnungen.
Uptime und Betriebszeit werden in ganzen Minuten angezeigt. **Last boot** bleibt
nach der ersten Zeitsynchronisierung fest und ist davor unbekannt.
Nutzungszähler und Reinigung lassen sich getrennt zurücksetzen. Die Reset-Tasten
und die optionalen Diagnose-Entitäten sind ab Werk deaktiviert. Die Entität
**Diagnostic history** enthält die letzten Ereignisse und die Summen je Fehlercode
in ihren Attributen. Unbekannte Zeitstempel und nicht verfügbare Messwerte sind `null`.

**Active dose mode** zeigt den gespeicherten Modus. Die drei deaktivierten
**Confirm**-Tasten ersetzen den alten Wahlschalter. Einen Moduswechsel an der
passenden Taste ausdrücklich bestätigen: Er löscht die vier Ziele und laufende
Korrekturen, aber keine Namen oder Zähler. Hat sich die Dosis-Konfiguration
seit der angezeigten Bestätigung geändert, wird der Tastendruck verworfen.
**Clear active … target** löscht nur das gewählte Ziel im aktuellen Modus und
prüft dieselbe Dosis-Revision.

Home Assistant zeigt Verbindung und Gewicht je vorhandener Gruppe an. Ohne zweite
Zuweisung teilen sich beide Gruppen die primäre Waage. Bei zwei Waagen verwendet
Gruppe 2 die sekundäre Waage; Änderungen an einer Zuweisung lassen die andere stehen.
Home Assistant kann eine Kalibrierung oder Program by Weight für Impuls- und Zeitdosen
vorbereiten. Erst ein Tastendruck an der Maschine startet den Vorgang.
**Program by Weight status** und **Calibration status** zeigen, ob die Maschine bereit
ist. **Cancel armed program or calibration** beendet nur die Vorbereitung.
**Hot water duration** ändert die Zeit für spätere manuelle Betätigung. Weder
Bezug, Heißwasser noch Rückspülen lassen sich aus der Ferne starten oder stoppen.
Beschäftigte Maschinen verwerfen Befehle; die gespeicherten Werte bleiben sichtbar.

Unter `brewpilot/<Hardware-ID>/` veröffentlicht die Maschine `state`, `maintenance`
und den getrennten Diagnoseverlauf `diagnostics` als JSON sowie `availability` als
`online` oder `offline` (Retain und Last Will). Unveränderte Wartungs- und
Diagnosedaten werden einmal pro Minute für neu verbundene Abonnenten wiederholt.
Befehle gehen an `brewpilot/<Hardware-ID>/<Schlüssel>/set`, **ohne Retain**.
Die Maschine ignoriert als retained zugestellte Nachrichten. Sie verwendet eine
Clean Session mit Befehls-QoS 0 und verwirft ausstehende Befehle der alten Verbindung.
Reset, Diagnose-Löschen, Ziellöschen und Moduswechsel brauchen ein Einmal-Ticket aus der aktuellen
Discovery-Konfiguration. Nach einem Versuch oder einer neuen Verbindung gilt das
alte Ticket nicht mehr. Für aufeinanderfolgende Aktionen auf die neue Discovery warten.
MQTT 3.1.1 entfernt das Retain-Kennzeichen bei Live-Zustellung an bestehende Abonnenten.
Ein solcher erstmaliger Befehl mit gültigem Ticket kann einmal ausgeführt werden;
spätere retained Zustellungen und Wiederholungen desselben Tickets bleiben wirkungslos.
Auch eigene Automationen dürfen daher Befehle nie mit Retain senden. Wenn bereits
der erste Retain-gesendete Befehl verhindert werden muss, muss der Broker Retain
gezielt auf `brewpilot/+/+/set` ablehnen. Retain bleibt für Discovery und
Verfügbarkeit erforderlich. Die mitgelieferte MQTT-Bibliothek unterstützt MQTT 5
Retain As Published nicht.

| Schlüssel | Inhalt |
| --- | --- |
| `backflush` | Rückspülzyklen, ganze Zahl 1–10 |
| `dose_left_single`, `dose_left_double`, `dose_right_single`, `dose_right_double` | Dosis in Impulsen, positive ganze Zahl (u32) |
| `scale_left_single`, `scale_left_double`, `scale_right_single`, `scale_right_double` | Zielgewicht in g, 1–100, ganze Zahl oder eine Nachkommastelle wie `36.5` |
| `machine_name` | Anzeigename, bis zu 32 UTF-8-Bytes ohne ASCII-Steuerzeichen; leer für den Werksnamen |
| `confirm_mode_volumetric`, `confirm_mode_weight`, `confirm_mode_timed` | Das veröffentlichte `payload_press` mit Einmal-Ticket und Dosis-Revision |
| `name_<Taste>` | Bis zu 32 UTF-8-Bytes ohne ASCII-Steuerzeichen, leer für die Tastenbeschriftung |
| `timed_<Taste>` | Positive ganze Millisekunden, nur im bereits aktiven Timed-Modus |
| `clear_target_<Taste>` | Das veröffentlichte `payload_press` mit Einmal-Ticket und Dosis-Revision; löscht nur dieses aktive Ziel |
| `tea_ms` | Dauer in positiven ganzen Millisekunden; startet keinen Bezug |
| `scale_assignment` | BLE-Adresse im Format `06:05:04:03:02:01/1/1` (Adresse/Adresstyp/Treiber). Treiber: 0 Acaia, 1 Bookoo, 2 Felicita |
| `secondary_scale_assignment` | Auf Zweigruppenmaschinen dasselbe Format für die zweite Waage; leer für gemeinsame Nutzung der primären Waage |
| `program_weight`, `calibrate_group1`, `calibrate_group2` | Zielgewicht in g bzw. `PRESS` zur Vorbereitung an einer vorhandenen Gruppe |
| `cancel_arm` | `PRESS` beendet nur eine noch nicht laufende Vorbereitung |
| `cleaning_pump_ms`, `cleaning_pause_ms`, `cleaning_cycles`, `cleaning_reminder_every` | Reinigungsparameter; Intervall `0` schaltet die Erinnerung ab |
| `reset_*`, `clear_diagnostics` | Das veröffentlichte `payload_press` mit Einmal-Ticket |

Alles andere ignoriert die Maschine. Der nächste Status zeigt den
tatsächlich gespeicherten Wert. Bei Verbindungsaufbau sendet die Maschine die
Discovery-Konfigurationen erneut mit Retain.

BLE `6E40000A-B5A3-F393-E0A9-E50E24DCCA9E`: READ liefert `[1, ID, Ergebnis, Verbindung]`.
Ergebnis: 0 gespeichert, 1 beschäftigt, 2 Speicherfehler, 3 ungültig. Verbindung:
0 aus oder pausiert, 1 WLAN-Aufbau, 2 MQTT-Aufbau, 3 online für den gewählten Modus. WRITE mit Antwort sendet pro Paket
`[1, neue ID (1–255), Paketnummer ab 0, bis zu 17 Nutzbytes]`. Dieselbe ID für alle
Pakete verwenden und im letzten Paket Bit 7 der Paketnummer setzen. Nutzdaten:
`[0]` zum Löschen oder `[Typ, Port low, Port high]` gefolgt von fünf nullterminierten
UTF-8-Feldern: SSID, WLAN-Passwort, Broker, Benutzername und MQTT-Passwort
(maximal 32/63/128/64/128 Bytes ohne Abschlussnull). Typ 1 steht für die bisherige
Konfiguration, Typ 2 wählt ausdrücklich MQTT ohne TLS und Typ `0x82` wählt TLS.
Port null mit SSID und leeren Brokerfeldern schaltet nur WLAN ein. Auf die ID im READ warten.

Ein Passwortfeld, das nur aus dem Byte 0xFF besteht, behält das gespeicherte
Passwort nur für dieselben Verbindungsdaten. Beim Wechsel von TLS zu Klartext
ist das für das MQTT-Passwort nicht zulässig. Kann die Firmware die bisherige Konfiguration
dafür nicht lesen, meldet sie einen Speicherfehler
und schreibt nichts. Eine vollständige Eingabe ohne 0xFF bleibt möglich.
BLE `6E40000B-B5A3-F393-E0A9-E50E24DCCA9E` (READ, verschlüsselt) liefert
`[Typ, Flags, Port low, Port high]` gefolgt von SSID, Broker und Benutzername,
jeweils nullterminiert. Flags: Bit 0 WLAN-Passwort gesetzt, Bit 1 MQTT-Passwort gesetzt.
Die Rückgabe verwendet Typ 1 oder `0x82`. Details zu Pakettypen und Rückkehr auf eine
ältere Firmware stehen im [BLE-Protokoll](machine-protocol.md#network-provisioning-stays-on-encrypted-ble).

Vor Freigabe auf beiden Maschinenmodellen prüfen: Kaltstart mit blockiertem SNTP,
anschließende Zeitsynchronisation, falscher Brokername, nicht vertrauenswürdige und
abgelaufene Zertifikate sowie ein erfolgreiches TLS-Login. Bei verbundenem WLAN
und bis zu drei BLE-Verbindungen wiederholt erfolgreiche und fehlerhafte TLS-Versuche
auslösen. Dabei maximale Laufzeit der Steuerungsschleife, Dauer des TLS-Handshakes,
freien und minimal freien Heap sowie den größten zusammenhängenden freien Block messen.
Der MQTT-Task hat wie die Steuerungsschleife Priorität 1 und keine feste Kernzuordnung.
Gleiche Priorität garantiert keine Reaktionszeit. Der Netzwerk-Timeout beträgt 3 Sekunden.
TLS benötigt bereits für die Ein- und Ausgabepuffer rund 33 KB.
Bedientasten und STOP dabei auch ohne erreichbaren Broker prüfen.

## Firmware aktualisieren

In der App unter **Settings → Firmware** im Abschnitt **Install over Wi-Fi**
mit **Check for updates over Wi-Fi** eine Online-Suche an der Maschine anfragen.
Die Suche startet keine Installation. Eine angebotene Version mit
**Install … over Wi-Fi** wählen und bestätigen. Die Maschine lädt selbst übers
Internet; das Handy braucht eine lokale WLAN-Verbindung zur Maschine, aber kein MQTT.

Mit **Check for updates over Bluetooth** (nach einem Fehler **Retry over Bluetooth**)
sucht das Handy selbst online. Erst **Install … over Bluetooth** überträgt das
Image an die Maschine. Dafür braucht die Maschine kein Internet. Während der
Übertragung in Reichweite bleiben und die App geöffnet lassen.

In Home Assistant beim BrewPilot-Gerät **Firmware** öffnen und **Installieren**
wählen. **Check for firmware update** stößt die Suche an. Die Maschine lädt wie
bei der App-WLAN-Installation selbst; ein Handy ist nicht nötig. WLAN und MQTT
bleiben bei der direkten Übertragung für Status und Fortschritt verfügbar, soweit
die Verbindungen bestehen. Beide direkten Wege bieten nur neuere passende stabile
Releases an und installieren nicht automatisch. Ist die Maschine beschäftigt oder
bricht der Download ab, den aktuellen Stand prüfen und einen neuen Versuch
ausdrücklich starten. Die Annahme der Anfrage bestätigt die Installation noch nicht.
Details für Clients stehen im [LAN-Protokoll](machine-protocol.md#install-a-compatible-firmware-release-over-lan).

### Firmware über Bluetooth aktualisieren

Einmal per USB geflasht, nimmt die Firmware signierte Updates über Bluetooth an.
Vom Mac aus (vorher `ble-monitor.py` beenden; `ota-upload.py` startet über `uv`
und installiert `bleak` selbst):

```sh
pio run -e rancilio-s27                    # schreibt firmware.bin und firmware.bin.sig
./tools/ota-upload.py                      # listet BrewPilots in Reichweite
./tools/ota-upload.py .pio/build/rancilio-s27/firmware.bin <Adresse>
```

Ohne Argumente scannt `ota-upload.py` zehn Sekunden und listet Adresse und Name
jeder Maschine (`BrewPilot-S27-…` oder `BrewPilot-M29-…`). Mit Image und Adresse
liest es das Image und die Datei `<Image>.sig` daneben (genau 64 Bytes). Beide
müssen im Arbeitsverzeichnis oder einem Unterverzeichnis liegen. Das Skript sucht die
Maschine mit dieser Adresse (bis 30 Sekunden) und prüft ihren Namen. Es sendet die
signierte Anfrage `[3, Größe, Signatur]`, wartet, bis die Maschine den Update-Modus
meldet, und schickt das Image in Fenstern zu 4096 Bytes. Nach jedem Fenster liest es den
Stand der Maschine und macht ab dem gemeldeten Offset weiter, falls Pakete verloren
gingen. Bleibt der Stand sechsmal hintereinander gleich, bricht es ab. Jeden
Bluetooth-Zugriff bricht es nach 10 Sekunden ab. Es spielt nur auf die
angegebene Maschine auf und meldet „Installed“ erst, wenn die Maschine den Neustart
bestätigt. Fehlt die Signaturdatei oder sind es nicht 64 Bytes, verbindet es gar
nicht erst. Meldet die Maschine ein Ergebnis wie „bad signature“ oder „image is for
another machine or PCB revision“, zeigt es den Klartext und endet mit Fehler.
Eine Maschine mit Protokoll 1 kennt nur die alte, unsignierte Anfrage und antwortet
„bad request“. Das erste Update auf Protokoll 2 erledigt die App oder USB.

### Während des Updates und beim Neustart

Beide Übertragungswege starten nur auf Anfrage und bei ruhender
Maschine: Kessel zuletzt als voll gemessen, keine Füllung, Pumpe aus, kein
Bezug, kein Tee, kein Rückspülen, kein Programmieren, und die laufende Firmware
ist mindestens 30 Sekunden alt. Sonst antwortet die Firmware mit „nicht
bereit“. **Während des Updates den Dampfhahn nicht öffnen.**

Schon eine in der App geöffnete Programmierung oder eine bereitstehende
Kalibrierung blockiert das Update. Im Update-Modus bleiben die Gruppen- und
Teeventile geschlossen und die Tasten ohne Wirkung. Die Waagensuche pausiert.
Bei Bluetooth-Übertragung pausieren auch WLAN und MQTT; nach einem Abbruch
verbinden sie sich wieder. Nur wenn
die Sonde „trocken“ meldet, füllt der Kessel wie gewohnt nach, damit das
Heizelement nicht trocken läuft. Nach dem Start und nach dem Update zählen
Tasten erst, wenn alle einmal losgelassen wurden; eine beim Einschalten
gehaltene Taste startet also nichts.

Jede Taste ist entprellt: Drücken und Loslassen zählen erst, wenn die Taste
20 ms lang durchgehend denselben Zustand hatte. Kontaktprellen und kurze
Störimpulse auf dem Tastaturkabel lösen so nichts aus.

Ändern sich Dosis, Zielgewicht oder Dosiermodus oder endet die Gewichtsprogrammierung, gilt eine
bereits gedrückte Taste nicht als neuer Bezug. Alle Tasten der betroffenen
Gruppe 20 ms loslassen und erneut drücken. STOP für laufende Bezüge bleibt
wirksam. Drücken beide Gruppen im selben Durchlauf eine Dosistaste für ein
gemeinsames Gewichtsziel, tariert Gruppe 1. Gruppe 2 startet keinen Ersatzbezug.

Beim Anfordern löscht die Firmware den Update-Bereich noch nicht. Sie löscht
ihn erst beim Schreiben, meist in 64-KiB-Blöcken (am Rand in 4-KiB-Sektoren).

Das Update endet mit einem Neustart, wenn das Image vollständig ist, seine
Signatur gültig ist und sein 64-Byte-Zielfeld bei Offset `0x120`
exakt dem der laufenden Firmware entspricht (`BrewPilot image: machine=<Maschine>
pcb=<Revision>`, mit Nullen aufgefüllt). Ein falsches Zielfeld bricht ab, sobald es
vollständig empfangen ist. Die Signatur prüft die Firmware nach dem letzten Byte. Erst nach allen Prüfungen wählt die Firmware das Image für den
nächsten Start aus. Der Neustart wartet auf einen bestätigt vollen Kessel. Eine
laufende Messung, eine trockene Sonde oder ein Lesefehler blockiert ihn auch
bei geschlossenem Füllventil. Beim Neustart sind die Ausgänge etwa 1–2 Sekunden aus.
Nur bei Bluetooth kann die App die Übertragung abbrechen. Bei einem Verbindungsabbruch
oder Übertragungs-Timeout läuft die alte Firmware weiter. Die neue Firmware gilt als gut, sobald sie
mindestens 30 Sekunden läuft, per Bluetooth sichtbar ist und die Maschine mit
bestätigt vollem Kessel im Leerlauf ist. Jeder Neustart davor startet
wieder die alte: Absturz, Loop-Watchdog, aber auch Ausschalten der Maschine.
**Nach einem Update mindestens 30 Sekunden warten und die Maschine bis zum Ende
der Kesselfüllung eingeschaltet lassen.** Eine Firmware, die nie per Bluetooth sichtbar wird, bleibt auf Probe
und wird beim nächsten Neustart verworfen. Bezüge während der Probe stehen
bis zur Bestätigung nur im RAM. Jeder Neustart davor verliert diese Einträge,
auch wenn die Maschine aus- und wieder eingeschaltet wird.

### Signierte Images

Die Firmware installiert nur Images, die mit dem BrewPilot-Firmwareschlüssel
signiert sind. Die Signatur ist ECDSA P-256 über den SHA-256 des ganzen Images, 64
rohe Bytes (r, dann s, je 32 Bytes Big-Endian). Sie liegt in einer eigenen Datei neben dem
Image, deren Name der des Images plus `.sig` ist (`firmware.bin.sig`).

Den SHA-256 bildet die Firmware, während das Image eintrifft, und prüft die
Signatur mit mbedTLS, bevor sie das Image für den nächsten Start auswählt. Bei
falscher Signatur bricht sie das Update mit Ergebnis 11 „falsche Signatur“ ab. Die
alte Firmware läuft weiter, und nichts wird zum Booten ausgewählt. Das gilt für
ein verändertes Image, für eine Signatur eines anderen Images und für eine
Signatur eines anderen Schlüssels. Der öffentliche Schlüssel steht in
`src/ble/FirmwareSigningKey.h` und ist einkompiliert.

Jeder Build wird signiert: `pio run`, `./tools/build-firmware.sh` und das
Release-Paket erzeugen `<Image>.sig`. Der private Schlüssel (PEM) kommt aus der
Umgebungsvariable `FIRMWARE_SIGNING_KEY` (der PEM-Text, wie im GitHub-Secret desselben
Namens) oder, wenn sie fehlt, aus `~/.brewpilot-keys/firmware-signing-key.pem`.
Im Release-Workflow bekommt nur der Paketschritt den Schlüssel und signiert die
Images selbst; der Build davor läuft ohne Schlüssel.
Ohne Schlüssel (zum Beispiel ein Pull Request aus einem Fork) baut die Firmware
trotzdem, schreibt `UNSIGNED` ins Log und löscht eine alte `.sig`; ein solches
Image lässt sich nur per USB flashen. Von Hand signiert
`./tools/sign-firmware.py Image.bin…` (benötigt `openssl`; `--require-key` macht
einen fehlenden Schlüssel zum Fehler). Das Werkzeug verweigert einen Schlüssel,
dessen öffentlicher Teil nicht der einkompilierte ist, und gibt den Schlüssel
nie aus. Der private Schlüssel gehört nie ins Repository, in Logs oder in Chats.
Mit einem neuen Schlüssel nehmen Maschinen nur noch Images dieses Schlüssels an;
das erste Image mit dem neuen öffentlichen Schlüssel muss noch mit dem alten
signiert sein.

Kopplung schützt Updates nicht: Jedes Handy in Reichweite kann [koppeln](#kopplung),
aber ohne Signatur keine Firmware installieren.

### Update-Protokoll

Beide Characteristics liegen im BrewPilot-Service und verlangen eine
verschlüsselte Verbindung (gekoppelt wird wie unter [Kopplung](#kopplung)
beschrieben). Zahlen sind Little-Endian.

| Characteristic | Richtung | Inhalt |
| --- | --- | --- |
| `6E400008-B5A3-F393-E0A9-E50E24DCCA9E` | WRITE | `03`, u32 Größe, 64 Byte Signatur: Update anfordern (69 Bytes); `02`: abbrechen. Die alte Anfrage `01`, u32 Größe, MD5 (Protokoll 1) lehnt die Firmware mit „ungültige Anfrage“ ab |
| `6E400008-…` | READ, NOTIFY | Status, 12 Bytes: Version 1, Phase, Ergebnis, 0, u32 empfangen, u32 Größe |
| `6E400009-B5A3-F393-E0A9-E50E24DCCA9E` | WRITE ohne Antwort | u32 Offset, bis 508 Bytes Image |

Phasen: 0 bereit, 1 wartet auf die Maschine, 2 empfängt (Update-Modus),
3 startet neu. Ergebnisse: 0 keines, 1 Maschine nicht ruhend, 2 ungültige
Anfrage, 3 Image zu groß, 4 Zeitüberschreitung, 5 Verbindung getrennt,
6 abgebrochen, 7 Flash-Fehler, 8 Image für andere Maschine oder Platine,
9 (nur Protokoll 1: MD5 falsch), 10 installiert, 11 falsche Signatur.

Die Firmware meldet den Status bei jedem Phasenwechsel, alle 4096 Bytes und bei
jedem verworfenen Paket (falscher Offset oder über die Größe hinaus). Pakete mit falschem Offset verwirft sie; die App
sendet dann ab dem gemeldeten Stand weiter. Nur die Verbindung, die das Update
angefordert hat, kann Daten senden oder abbrechen.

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

`false` deaktiviert die Flowmeter-Interrupts und die Impulsüberwachung. Es
schaltet nicht auf Timed um. Ohne Impulse kann ein Impulsbezug sein Ziel nicht
erreichen. Mit Continuous stoppen und keine Impulsdosen einlernen.

**15 s ohne Impuls:** Bei einem impulsabhängigen Bezug, Lernbezug oder einer
Kalibrierung warnen App und Home Assistant. Die Warnung stoppt das Wasser nicht.
Sie verschwindet beim nächsten Impuls oder am Ende des Bezugs. Zeitdosen und
normale Gewichtsbezüge lösen diese Warnung nicht aus. Die Grenze steht als
`noPulseLimitMs` in der Maschinenkonfiguration, bei S27 und M29 gleich.

Nach 120 Sekunden ununterbrochener Boilerfüllung warnen die App und Home
Assistant. Die Warnung endet mit der Füllung. Sie schaltet weder Pumpe noch Ventil
ab und muss nicht quittiert werden. Die Füllung endet wie bisher nach einem
„voll“-Sample und der Nachfüllverzögerung.

## Gruppendosis programmieren

Am Tastenfeld lassen sich **Volumetric** und **Timed** einlernen. Im Modus
**Brew by weight** werden die Zielgewichte in den Einstellungen geändert.

1. An einer inaktiven Gruppe Continuous drücken und etwa zwei Sekunden halten.
   Der kurz gestartete Bezug stoppt; **nur diese Gruppe** ist zum Programmieren
   reserviert und wartet auf die Auswahl einer ihrer vier Dosistasten.
2. Continuous loslassen und die gewünschte Dosistaste **derselben Gruppe** drücken.
   Der Lernbezug ignoriert die alte Dosis. Volumetric lernt die Impulszahl,
   Timed die Ventilöffnungszeit. Der kurze Bezug aus Schritt 1 zählt nicht mit.
3. Mit Continuous **derselben Gruppe** stoppen und speichern. Die Programmierung
   endet damit. Vor der Dosisauswahl bricht diese Taste den Modus ohne Wasser ab.

Die andere Gruppe arbeitet normal weiter. Nur die reservierte Gruppe kann
den Lernbezug starten oder speichern. Die gespeicherte Dosis gilt für beide
Gruppen und ändert keinen bereits laufenden Bezug.

## Tee programmieren

1. **Tee** drücken und etwa zwei Sekunden halten. Ein eventuell laufender
   Teebezug stoppt; Tee ist jetzt zum Programmieren reserviert.
2. Tee loslassen und erneut kurz drücken. Dieser neue Bezug lernt die Dauer
   und ignoriert die bisher gespeicherte Teezeit.
3. Tee erneut drücken, um zu stoppen, die Dauer zu speichern und den Modus zu verlassen.

Das funktioniert auch ohne gespeicherte Teezeit oder wenn diese kürzer als die
Haltezeit ist. Ein Continuous-Hold an einer Gruppe aktiviert keine Teeprogrammierung.

Es kann nur eine Programmiersitzung gleichzeitig geben, von der Auswahl bis
zum Speicherversuch. Das gilt auch für die Waage und die Kalibrierung.
Bei gleichzeitiger Auswahl prüft die Firmware zuerst Gruppe 1, dann Gruppe 2,
dann Tee. Andere normale Bezüge können weiterhin gestartet und unabhängig
gestoppt werden.

Ungültige Ergebnisse ersetzen die bisherige Einstellung nicht. Bei einem
Speicherfehler endet der Lernbezug trotzdem. War unklar, ob die Gruppendosis
gespeichert wurde, bleiben die Dosistasten bis zum erneuten Einlesen im
Leerlauf gesperrt. Danach gilt der tatsächlich gespeicherte Wert.

## Rückspülen

Zum Rückspülen an der S27 im Leerlauf **Dosis 1 und Continuous** drücken.
Die erste Taste gedrückt halten und die zweite innerhalb von 150 ms drücken.
Beide Reihenfolgen funktionieren. Einzeln starten diese Tasten beim Loslassen
oder nach 150 ms. Beim Programmieren und Stoppen gibt es keine Wartezeit.

An der M29 bleibt es bei **Dosis 1 und Dosis 4** derselben Gruppe.
Zum Abbrechen auf beiden Maschinen die Tasten loslassen und **Continuous** erneut
drücken. Das funktioniert auch in den Rückspülpausen.

Standard sind fünf Zyklen mit je 10 Sekunden Pumpzeit und 5 Sekunden Pause
zwischen den Zyklen. Die App unter **Cleaning settings** und Home Assistant
stellen Dauer, Pause und Zykluszahl für beide Gruppen ein. An der M29 können beide
Gruppen gleichzeitig rückspülen. Bezieht die andere Gruppe währenddessen Wasser,
zeigen **Maintenance** in der App und Home Assistant eine Warnung auch in den
Rückspülpausen.

Die Firmware zählt Bezüge ab fünf Sekunden je Gruppe. Ab 100 solchen Bezügen
ist standardmäßig eine Reinigung fällig. Ein vollständiger Rückspülgang setzt
den Zähler dieser Gruppe zurück, ein Abbruch lässt ihn unverändert. Das Intervall
0 schaltet nur die Erinnerung aus. Die App zeigt den Stand unter **Maintenance**.
Dort und in Home Assistant lässt sich der Reinigungszähler getrennt von den
Nutzungszählern zurücksetzen.
