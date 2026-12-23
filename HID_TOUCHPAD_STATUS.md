# USB/HID-Touchpad — Status: 🟡 UNGETESTET AUF ECHTER HARDWARE

**Teil von:** Phase 9.5, Abschnitt 3.1 (Ergänzung — Rücksprache: das
eigene Laptop hat kein PS/2-Touchpad, sondern ein modernes USB/HID-
Touchpad, kein Synaptics-PS/2-Gerät wie in `touchpad.c`).

**Dateien:** `usb_hid_touchpad.h`, `usb_hid_touchpad.c` (~260 Zeilen),
plus kleine Anpassungen in `usb_hid.c` (Einhängung in `usb_hid_poll()`,
Berichtspuffer 8→64 Byte) und `kernel.c` (`usb_hid_touchpad_tick()`).

## Der grundsätzliche Unterschied zu `touchpad.c` (PS/2)

Ein PS/2-Synaptics-Touchpad spricht IMMER dasselbe, fest dokumentierte
Protokoll — deshalb konnte `touchpad.c` Byte-Offsets direkt
hinschreiben. Ein USB/HID-Touchpad beschreibt sein Berichtsformat
dagegen **selbst**, geräteabhängig, über einen HID-Report-Deskriptor,
den das Gerät bei der Enumeration bereitstellt — das ist der Grund,
warum Windows/Linux dafür einen generischen HID-Parser mitbringen,
keine feste Tabelle. Feste Byte-Offsets wären hier schlicht falsch.

## Was umgesetzt ist

- Ein **minimaler HID-Report-Deskriptor-Parser** (`hid_deskriptor_parsen()`),
  der beim ersten Sehen eines HID-Geräts ohne Boot-Protocol
  (`interface_protokoll == 0`, der Normalfall für moderne Precision-
  Touchpads) per `GET_DESCRIPTOR(Report=0x22)` den Report-Deskriptor
  abholt und darin nach genau den Feldern sucht, die ein "Windows
  Precision Touchpad" laut Microsofts eigener Spezifikation hat:
  - Usage Page Digitizer (0x0D), Usage Tip Switch (0x42) — Finger
    aufgelegt?
  - Usage Page Generic Desktop (0x01), Usage X (0x30) / Y (0x31)
  - Usage Page Button (0x09), Usage 1 — physischer Klick ("Clickpad")
  - Usage Page Digitizer, Usage Contact Count (0x54) — gefunden, aber
    aktuell nicht ausgewertet (nur der erste Kontakt zählt, siehe unten)
- Nur der **erste Kontakt** wird ausgewertet (kein echtes
  Mehrfinger-Scrollen/Zoomen) — dieselbe bewusste Beschränkung wie
  beim PS/2-Touchpad
- Delta-Bildung zwischen aufeinanderfolgenden absoluten Positionen,
  Einspeisung über `mouse_inject()` — dieselbe Cursor-/Klick-Logik
  wie PS/2-Maus, USB-Boot-Maus und PS/2-Touchpad
- Tippen als Linksklick, mit einer relativ zum gemeldeten
  Logical-Maximum/-Minimum skalierten Bewegungsschwelle (2 % des
  X-Wertebereichs) statt eines festen Absolutwerts — ein fester Wert
  wäre nur zufällig für irgendein Gerät richtig, siehe oben
- Physischer Klick-Button (Clickpad-Fläche), falls im Deskriptor
  gefunden

## Bewusste Einschränkungen des Parsers

Deckt NUR den in der Microsoft-PTP-Spezifikation üblichen einfachen
Fall ab: ein Report-Count-1-Feld mit genau einer vorausgehenden
Usage-Angabe pro gesuchtem Feld. Nicht unterstützt:
- Long Items (Präfix 0xFE) — kommen in der Praxis praktisch nie vor
- Push/Pop-Stack, Delimiter
- Usage-Minimum/-Maximum-Bereiche über mehrere Bits/Felder hinweg
  (z.B. mehrere Tasten B1..B3 als ein Array-Feld statt einzelner
  Report-Count-1-Felder)

Schlägt der Parser deshalb bei einem bestimmten Gerät fehl (X/Y/
TipSwitch nicht alle gefunden), bleibt das Gerät einfach ungenutzt —
sicherer Fehlschlag, kein Absturz, keine falschen Werte.

## I2C-HID nicht abgedeckt

Manche neuere Laptops binden das Touchpad über I2C statt USB an
("I2C-HID", ACPI-Gerät statt USB-Gerät). Falls das der Fall ist, wird
das Touchpad hierüber **gar nicht erst sichtbar** — es taucht in der
USB-Geräteliste schlicht nicht auf. Das wäre ein komplett eigenes,
neues Vorhaben (ACPI-Geräteerkennung + I2C-Host-Controller-Treiber),
nicht Teil dieser Änderung.

## Offene Unsicherheiten (ehrlich benannt, wie bei den anderen
Hardware-Treibern in diesem Projekt)

1. **Y-Achsen-Richtung ungetestet.** Angenommen: positiv = Bildschirm
   nach unten (wie bei der normalen USB-Boot-Maus). Falls sich der
   Zeiger vertikal spiegelverkehrt bewegt, wäre ein Minus vor `dy` in
   `usb_hid_touchpad_bericht_verarbeiten()` der Fix.
2. **Der Parser wurde noch nie gegen einen echten HID-Report-
   Deskriptor getestet** — nur gegen die Spezifikation und den
   eigenen Kopf. Ob die Bit-Arithmetik (`hid_bits_lesen()`) und die
   Report-ID-Behandlung bei einem *echten*, mehrfach verschachtelten
   Touchpad-Deskriptor wirklich exakt so funktionieren, ist unbestätigt.
3. **`usb_bericht_abholen()`/der Interrupt-Endpunkt** wird bei der
   Enumeration schon für JEDES Gerät mit einem Interrupt-IN-Endpunkt
   eingerichtet (nicht auf Boot-Protocol-Geräte beschränkt) — das
   sollte für ein Touchpad automatisch mitlaufen, wurde aber nie an
   echter Hardware bestätigt.
4. **Tap-Bewegungsschwelle (2 % des X-Bereichs)** ist eine Faustregel,
   keine aus echten Geräten abgeleitete Kalibrierung.

## Testen

Kein Weg, das in QEMU zu prüfen — QEMU emuliert kein HID-Precision-
Touchpad. Muss auf dem eigenen Laptop getestet werden.

**Erste Anlaufstelle bei Problemen:** serielles Debug-Log prüfen —
`usb_hid_touchpad_pruefen()` meldet klar, ob X/Y/TipSwitch gefunden
wurden ("Touchpad erkannt") oder nicht ("Kein Touchpad erkannt").
Meldet es "nicht gefunden", obwohl ein Touchpad da sein sollte, wäre
der nächste Schritt, den rohen Report-Deskriptor-Hexdump auszugeben
(aktuell nicht eingebaut, aber leicht ergänzbar) und von Hand mit der
HID-Spezifikation abzugleichen.

**Erwartete Anzeichen bei erfolgreicher Erkennung:** Fingerbewegung
bewegt den Cursor, kurzes Antippen löst einen Linksklick aus, ein
Fingerdruck auf die Fläche (Clickpad) ebenfalls.

---

# I2C-HID-Touchpad — Status: 🟡 UNGETESTET AUF ECHTER HARDWARE

**Dateien:** `hid_report_parser.{c,h}` (aus `usb_hid_touchpad.c`
herausgelöst, jetzt von USB UND I2C gemeinsam genutzt — die Bit-
Sprache eines HID-Report-Deskriptors ist transportunabhängig),
`i2c_designware.{c,h}` (Controller-Treiber), `i2c_hid_touchpad.{c,h}`
(Geräteerkennung + Protokoll), plus `acpi_alle_tabellen_sammeln()`
in `acpi.c`/`acpi.h`.

## Warum das ein ganz anderes Kaliber ist als der USB-Treiber

Ein USB-Touchpad beschreibt sich vollständig selbst (HID-Report-
Deskriptor per Kontrolltransfer abholbar, Gerät bereits über USB
enumeriert und adressierbar). Ein I2C-HID-Touchpad braucht **zusätzlich**:
einen I2C-Host-Controller-Treiber (neue Hardware-Bus-Ebene), und zwei
Informationen, die normalerweise nur über echte ACPI-AML-Auswertung
kommen — was dieses Projekt bewusst nicht kann (kein vollständiger
AML-Interpreter, siehe `acpi.c`). Deshalb: **geraten statt ausgewertet**,
mit dem Nutzer abgesprochen ("Allgemeinheit ist der Schlüssel").

## Die drei umgangenen Unsicherheiten

1. **Welcher I2C-Controller?** Ein Laptop hat typischerweise mehrere
   (`PCI-Klasse 0x0C80`, "Serial IO I2C"). Welcher am Touchpad hängt,
   steht normalerweise im ACPI-`_CRS` als Namenspfad
   (`ResourceSource`, z.B. `\_SB.PCI0.I2C1`) — das aufzulösen bräuchte
   eine echte ACPI-Namensraum-Traversierung. **Umgangen:** alle
   gefundenen Controller der Reihe nach ausprobieren.
2. **Welche I2C-Adresse?** Steht im selben `_CRS`-Deskriptor als
   reine Zahl — das ist ein statischer Buffer, per Byte-Suche direkt
   lesbar (`acpi_i2c_adressen_sammeln()`), keine Methode nötig.
3. **Welches Register für den HID-Deskriptor?** Kommt normalerweise
   NUR über `_DSM` (eine echte ausgeführte AML-Methode mit
   GUID-Argument) — nicht auswertbar ohne AML-Interpreter.
   **Umgangen:** eine kurze Liste gängiger Werte durchprobieren
   (`0x0001, 0x0005, 0x000A, 0x0020, 0x0058, 0x0100, 0x1000, 0x2000,
   0x3000`), jeder Treffer sofort dreifach validiert
   (`wHIDDescLength==30` UND `bcdVersion==0x0100` UND anschließend ein
   plausibler Report-Deskriptor mit X/Y/TipSwitch) — ein Zufallstreffer
   auf allen drei Prüfungen gleichzeitig ist praktisch ausgeschlossen.

## Sicherheitsaspekt: Sondieren unbekannter I2C-Geräte

Jeder Leseversuch beginnt mit einem **Schreibzugriff** (Registerpointer
setzen) an eine I2C-Adresse, deren Identität wir nicht kennen — könnte
theoretisch ein anderer Chip sein (Audio-Codec, Laderegler, Sensor).
Bewusst **kurz gehaltene** Ratelisten (keine Suche über den ganzen
Adress-/Registerraum) und schnelles Abbrechen bei NACK (`TX_ABRT`,
siehe `i2c_designware.c`) halten das Risiko klein — ausdrücklich mit
dem Nutzer abgesprochen, nicht stillschweigend entschieden.

## Weitere Vereinfachungen

- **Kein GPIO-Interrupt** — ein GPIO-Controller-Treiber für die
  INT-Leitung wäre ein eigenes Vorhaben. Stattdessen wird das
  Eingaberegister gepollt (`i2c_hid_touchpad_tick()`, alle 2 Ticks
  ≈ 20 ms) — funktional gleichwertig, nur weniger effizient.
- **Taktfrequenz (SCL High-/Low-Count) bewusst nicht neu programmiert**
  — die richtigen Werte hängen von der tatsächlichen Referenztakt-
  Frequenz der Plattform ab, die wir nicht kennen. Wir übernehmen,
  was die Firmware beim Boot bereits eingestellt hat.
- **AMD-Plattformen:** Die Registeroffsets stammen aus dem
  öffentlichen DesignWare-Register-Datenblatt: Intel LPSS UND viele
  AMD-Chipsätze lizenzieren denselben IP-Kern, sollte also
  grundsätzlich auch dort funktionieren — nirgends bestätigt.

## Testen

Kein Weg, das in QEMU zu prüfen — QEMU emuliert keinen Intel-LPSS-
I2C-Controller mit echtem HID-over-I2C-Gerät dahinter (Stand dieser
Sitzung). Muss auf echter Laptop-Hardware getestet werden.

**Erste Anlaufstelle bei Problemen:** serielles Debug-Log —
`i2c_hid_touchpad_init()` meldet entweder "Touchpad erkannt" (mit
Adresse + gefundenem Register) oder an welcher Stelle die Kette
abgebrochen ist (kein Controller / keine ACPI-Adresse / kein
passendes Register gefunden).

---

# Nachtrag 26.11.2026 (Hardware-Befund Surface Go 2)

Parser neu (Usage-Listen und -Bereiche, Report Count > 1, Push/Pop, Bitzaehler je Berichtstyp und Report-ID),
Deskriptoren bis 4096 Byte, Berichtsmodus fuer USB-Geraete mit Touch/Maus (auch zusammen mit einer Tastatur),
Eingabemodus (Touchpad 3, Touchscreen 2), I2C-Controller der Klasse 0x1180, Einschalten von D3/Reset.
Die Einschraenkungen oben ("nur Report Count 1", "I2C-HID nicht abgedeckt") gelten nicht mehr.
Einzelheiten: HARDWARE_NOV2026.md, Abschnitt "Hardware-Fehler 26.11.2026".

## Touchscreen-Pruefung (Dez 2026)
- USB-HID-Touchscreen: der Parser und die Zustandsmaschine (absolute Position, Tippen = Klick, Wischen = Ziehen, Halten = Rechtsklick, Zwei-Finger-Scrollen) waren schon da. Neu: der Geraete-Manager nennt ein erkanntes Touchscreen-Geraet "USB-Touchscreen" statt "USB-Touchpad".
- Host-Test `tools/hid_touch_test` um ein Windows-uebliches Touchscreen-Layout erweitert (Report-ID 3, Tip/In-Range/Kontakt-ID/X/Y, Kontaktanzahl): Felder werden gefunden, Position auf das Display abgebildet, Tippen gibt einen Klick, ein Bericht mit anderer Report-ID bewirkt nichts.
- **I2C-HID-Touchscreen: nicht getestet.** QEMU hat kein I2C-HID-Geraet; der Weg (`i2c_hid_touchpad.c`, Eingabemodus 2, Controller-Einschalten) bleibt unveraendert und wurde nur gelesen, nicht auf Hardware ausgefuehrt.
- Ebenfalls nicht getestet: ein echter USB-Touchscreen am Geraet.
