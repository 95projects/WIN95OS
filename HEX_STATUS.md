# Hex-Editor (HEX.ELF) und gemeinsame Grundlage

Stand: nur in QEMU getestet (Tastatur per sendkey, Maus per eingespeisten Ereignissen),
**nicht auf echter Hardware**.

## Neu in der Grundlage (gilt auch fuer die folgenden Programme)
- **Tasten Pos1 / Ende / Einfg / Entf** kommen als `EVT_KEY` (`KEY_POS1` 0x01, `KEY_ENDE` 0x02,
  `KEY_EINFG` 0x03, `KEY_ENTF` 0x7F) — PS/2 (Set 1, mit 0xE0-Praefix) und USB-HID.
  Nur Programmfenster bekommen sie; Kernel-Fenster ignorieren sie wie die Pfeiltasten.
- **Modifier**: `EVT_KEY.param2` traegt Strg (`MOD_STRG`=1) und Shift (`MOD_SHIFT`=2) **zum Zeitpunkt
  des Tastendrucks** (nicht beim Abholen — sonst gehen Strg+Taste bei schnellem Tippen verloren).
  `modifiers()` (SYS 141) liefert den aktuellen Zustand, z.B. fuer Shift-Klick.
  Die USB-Tastatur meldet ihre Modifier jetzt ebenfalls (`keyboard_usb_modifier`).
- **Ordner lesen**: `dir_open / dir_read / dir_close / file_stat` in `w95lib` (`struct dir_eintrag`).
- **Dateidialog** `userlib/dateidialog.h`: `datei_dialog(win, breite, hoehe, speichern, titel, ext, pfad)`.
  Ordner-Navigation, Filter, Namensfeld, Ueberschreib-Rueckfrage (Enter ein zweites Mal).

## Hex-Editor
Dateien bis 1 GB (die Datei liegt ganz im Arbeitsspeicher). Hex- und Textspalte (Tab wechselt), Einfuegen/Ueberschreiben (Einfg),
Entf/Rueck, Auswahl (Shift+Pfeile, Maus ziehen, Strg+A), Strg+C/X/V (interne Zwischenablage, 1 MB),
Rueckgaengig (Strg+Z, 8192 Schritte), Suchen (Strg+F, Text oder Hex; Strg+R weiter),
Gehe zu (Strg+G, hex; `+` = relativ), Dateninspektor (8/16/32/64 Bit, float, double, little endian),
Strg+O / S / W (Oeffnen / Speichern / Speichern unter), Strg+N neu. Bildlaufleiste per Maus.

## Grenzen
- Groessere Dateien als 1 GB bzw. als der freie Arbeitsspeicher werden nicht vollstaendig geladen; Speichern ist dann gesperrt.
- Geprueft in QEMU (23.12.2026): 20-MB-Datei laden, erstes Byte aendern, ein Byte anhaengen, speichern - Ergebnis byte-genau.
- Speichern loescht die Datei und schreibt sie neu (kein atomares Umbenennen im VFS). Bei Fehler
  bleiben die Daten im Speicher, das Programm meldet es.
- US-Tastaturbelegung, keine Umlaute (Schrift nur ASCII).
- Zwischenablage ist programmintern (nicht mit anderen Programmen geteilt).

## Dateizuordnung (Doppelklick im Explorer)
`explorer_datei_oeffnen()` in `kernel/explorer.c` ordnet Endungen Programmen zu. Neu:
`.CAD` -> CAD.ELF, `.BIN` und `.DAT` -> HEX.ELF. Das Programm bekommt den vollen Dateipfad als
**Startargument**: `start_arg(buf, max)` in `w95lib` (SYS 142, `elf_load_and_run_arg()` im Kernel).
**Regel fuer alle kuenftigen Programme:** neue Dateiendung immer dort eintragen und den
"Bekannt: ..."-Hinweistext mit ergaenzen (Hinweisfenster dafuer auf 460 px verbreitert).

## Knoepfe
Alle Tastenfunktionen gibt es auch als Knoepfe (2 Zeilen oben: Neu, Oeffnen, Speichern, Unter..., Zurueck, Kopieren, Ausschn., Einfuegen, Alles, Loeschen, Suchen, Weiter, Gehe zu, Einfg, Hex/Text, Anfang, Ende). Waehrend einer Eingabe in der Statuszeile (Suchen/Gehe zu) sind die Knoepfe aus. Siehe UI_KONVENTION.md. Nur in QEMU getestet (Klicks per Testcode).
