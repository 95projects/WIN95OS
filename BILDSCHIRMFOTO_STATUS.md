# Bildschirmfoto (`kernel/bildschirmfoto.c/.h`)

- Starten: **Windows-Taste + S**, **Druck-Taste** oder Startmenue > **Bildschirmfoto** (Knopf zum selben Vorgang).
- Der Bildschirm wird abgedunkelt eingefroren; mit gedrueckter linker Maustaste ein **Auswahlrechteck** aufziehen (die Groesse steht daneben), Loslassen speichert.
  Eingabetaste = ganzer Bildschirm, Esc = abbrechen. Ein Rechteck unter 4 Punkten Kantenlaenge gilt als Versehen, die Auswahl geht weiter.
- Gespeichert wird als unkomprimiertes 24-Bit-BMP in `C:\BENUTZER\<Name>\EIGENE\BILDER\FOTOnnnn.BMP` (ohne angemeldeten Benutzer wie frueher `C:\BILDER\FOTOnnnn.BMP`) (naechste freie Nummer, bis 9999) und zusaetzlich in die Zwischenablage (in Paint einfuegbar).
  Danach steht ein Hinweisfenster mit dem Dateinamen. Der Mauszeiger ist nicht im Foto; Startmenue/Menues sind nicht darin, wenn sie zum Zeitpunkt der Aufnahme geschlossen sind.
- Die Windows-Taste allein oeffnet das Startmenue jetzt beim **Loslassen** (wie unter Windows), nicht mehr beim Druecken - sonst waere Win+S nicht moeglich.
- Grenzen: nur der Bildschirminhalt des Kernels (Fenster, Desktop), kein Bild von Bildschirmschoner/Boot; Programme laufen waehrend der Auswahl weiter, ihre Aenderungen sieht man erst nach der Aufnahme.
  Kein PNG (BMP ist gross: Vollbild ca. 2 bis 8 MB), keine Verzoegerung/Zeitschaltung.
- Getestet in QEMU: Win+S, Rechteck aufziehen, Speichern (BMP 200x120 mit dem Programm `mdir/mcopy` aus dem Image gelesen und geoeffnet: Groesse und Farbe stimmen).

## 23.10.2026 – Pfade und Shell
- Sprache und WLAN: `SPRACHE.CFG` und `WLAN.CFG` liegen jetzt in `C:\WIN95OS` (statt `C:\SYSTEM`). Alte Dateien in `C:\SYSTEM` werden beim Laden noch gelesen und nach dem ersten Speichern entfernt. Die uebrigen CFG-Dateien in `C:\SYSTEM` bleiben unveraendert.
- Bildschirmfotos landen im Benutzerordner (`...\EIGENE\BILDER`).
- Kernel-Shell: `rmdir`/`rd` kennen `/s` (samt Inhalt, mit Rueckfrage nach Warnstufe) und `/q`. In QEMU getestet (verschachtelter Ordner, leerer Ordner, fehlender Ordner); die Konfig-Verlegung und der Fotoordner sind nur gebaut, nicht gesondert in QEMU geprueft.
- Auch die uebrigen Einstellungsdateien liegen jetzt in `C:\WIN95OS`: `TASTATUR.CFG`, `SKALIERUNG.CFG`, `NETWORK.CFG`, `UPDATE.CFG`, `BLUETOOTH.CFG`, `USBCFG.DAT`. Beim ersten Zugriff wird die alte Datei aus `C:\SYSTEM` (byteweise) verlegt und geloescht (`config_datei_verlegen()` in `config.c`). `MANIFEST.DAT`, `SICHERUNG` und `SYSTEM.DAT` bleiben in `C:\SYSTEM`. Reparatur und Bootmanager ("Einstellungen zuruecksetzen") kennen beide Orte. Nur gebaut, die Verlegung nicht gesondert in QEMU geprueft.
