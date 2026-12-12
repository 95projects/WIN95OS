# Warnstufen — Verdrahtung (Oktober 2026)

Problem: Die sechs Warnstufen (Systemsteuerung > Win95OS Sicherheit) waren nur an wenigen Stellen angeschlossen
(Speichern-Dialog, Papierkorb leeren, Update, `echo >`). Stufe 5/6 hatten gar keinen Ausloeser.

Jetzt: `kernel/schutz.c/.h` entscheidet zentral, welche Stufe ein Pfad beruehrt
(1 Benutzer, 2 System = Ordner WIN95OS / SYSTEM.DAT, 3 KERNEL.BIN/.SUM, 4 BOOTX64/BOOTMGR .EFI/.SUM).

Angeschlossen:
- Shell: `del` (Stufe 1, endgueltig), `ren`, `copy` (Ziel), `rmdir` (nur Systempfade), `echo >` (wie bisher), neu: `warntest <1-6>`.
- Explorer: Loeschen (in den Papierkorb), Einfuegen/Ausschneiden, Umbenennen - nur bei Systempfaden.
- diskpart (Kernel-Shell): Stufe 5 = create table / delete partition / clean, Stufe 6 = format. Ist die Stufe
  abgeschaltet, entfaellt die JA-Abfrage. Bootmanager-Shell fragt immer (dpb_bestaetigung() = 1).

Nicht getestet auf Hardware / in QEMU (nur Build). Offen: Programme, die selbst Systemdateien schreiben
(ausser ueber den Speichern-Dialog), laufen weiter ohne Rueckfrage.

Stufe 5/6 betreffen nur diskpart in der Kernel-Shell. Festplatten-Applet, Installer, kopietest/installtest und die Bootmanager-Shell fragen immer (bewusst nicht abschaltbar; der Bootmanager hat keine Warnstufen).
