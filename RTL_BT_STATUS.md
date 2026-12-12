# Realtek-Bluetooth (kernel/bt_realtek.c)

## Was es tut
Realtek-USB-Bluetooth-Chips (z. B. der Bluetooth-Teil einer RTL8822BE-Karte) laufen nach dem Einschalten nur
mit ihrem ROM. Ohne nachgeladenen Patch ("Firmware") koppeln und verbinden sie nicht zuverlaessig.
`bt_realtek.c` laedt diesen Patch, bevor die normale HCI-Initialisierung beginnt (Vorlage: Linux btrtl.c):

1. HCI_Read_Local_Version -> Chip anhand lmp_subver/hci_rev/hci_ver bestimmen (Tabelle im Code).
   Kein Treffer: kein ungepatchter Realtek-Chip, ganz normaler Start. Bei bekannten Realtek-USB-Herstellernummern
   einmal Hersteller-Reset 0xFC66 und erneut fragen (Chip nach Warmstart schon gepatcht).
2. ROM-Version (0xFC6D), Schluesselnummer (0xFC61).
3. Datei `<chip>_fw.bin` (eingebunden oder `C:\<name>`), optional `<chip>_config.bin`.
4. Patch herausziehen ("Realtech" v1 / "RTBTCore" v2, Projektnummer gegen den Chip geprueft), Konfiguration anhaengen.
5. 0xFC20 in 252-Byte-Stuecken; danach Version erneut lesen; dann normale Initialisierung.

Status/Fehler stehen unter Systemsteuerung > Treiber > Bluetooth ("Realtek-BT: Firmware wird geladen, 40 %",
"Firmware fehlt: ...", "Firmware passt nicht (Code n)", "Firmware-Laden fehlgeschlagen bei Stueck n").
Die Erkennung haengt nicht von der USB-Herstellernummer ab.

## Was getestet ist
- QEMU mit Test-Dongle (tools/bt_dongle/dongle.py, `REALTEK=rom|warm`): Versionsabfrage, Chip-Erkennung RTL8822B,
  Download aller 58 Stuecke mit richtigem Index, Byte-genauer Vergleich des gesendeten Patches mit dem erwarteten,
  Warmstart-Pfad (Reset 0xFC66), danach normale Initialisierung. Normaler (Nicht-Realtek-)Adapter startet unveraendert.

## Was NICHT getestet ist
- Echter Realtek-Chip. QEMU kann keinen nachbilden. Ob der Chip Patch und Reihenfolge annimmt, zeigt erst der Versuch.
- Index-Umlauf bei mehr als 126 Stuecken (nur nach Linux-Vorlage umgesetzt; 8822B braucht 58).
- Konfigurationsdatei rtl8822b_config.bin fehlt im Projekt; Linux wuerde ohne sie abbrechen, hier laeuft der Treiber weiter.
- Chips mit v2-Format (RTBTCore) sind nach Vorlage umgesetzt, ohne passende Datei im Projekt ungetestet.

## Zusammenhang mit der Meldung "keine Antwort vom Geraet"
Diese Meldung kommt vom HID-Teil (Maus/Tastatur koppeln), nicht vom Adapter. Sie erscheint, wenn eine Stufe zu lange
ohne Antwort bleibt. Der Text nennt jetzt die Stufe (Verbinden / Kopplung / Geraeteabfrage / Kanalaufbau).

## Nachtrag: Kopplung mit PIN (Lenovo Bluetooth-Maus)
Die Uhr "keine Antwort vom Geraet" lief ab dem Start der Verbindung weiter, auch waehrend der PIN-Dialog offen war
(Frist 20 s inkl. Eintippen). Jetzt: Uhr steht, solange eine PIN abgefragt wird; Kopplungsphase hat 60 s Frist.
Aus dem Code gefunden, an echter Hardware nicht bestaetigt.

## Nachtrag: Ereignis-Spur (Bluetooth -> Details >>)
Zeigt die letzten 8 wichtigen HCI-Ereignisse mit Zeitmarke in Ticks (Verbunden/Getrennt mit Status und Grund, Befehl abgelehnt,
PIN verlangt, Authentifizierung, Verschluesselung ...). Zweck: an der echten Maus sehen, ob das Verbinden scheitert, die
Verbindung vom Geraet getrennt wird, oder nur ein Zeitgeber zu frueh ablaeuft (Ticks sollten ~100 pro Sekunde sein).
