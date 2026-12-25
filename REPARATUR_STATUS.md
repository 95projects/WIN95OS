# Win95OS Reparatur (Rettung eines installierten Systems vom Live-Medium) — Stand 08.10.2026

**Grundregeln (Quadrat):** "Der Nutzer hat das letzte Wort, immer." Nichts laeuft von selbst, nichts wird
empfohlen; jeder Text sagt nur, was passiert. Aenderungen am System erst nach "Ausfuehren".

## Einstieg
- Startauswahl des Live-Mediums: Knopf **Reparieren** (neben Installieren / Live-System ausprobieren).
  Das Fenster ist dann modal; nach dem Schliessen erscheint die Startauswahl wieder.
- Systemsteuerung: Applet **Win95OS Reparatur** (auch auf einem laufenden System nutzbar).

## Ablauf (kernel/reparatur.c)
1. **Suche** (im naechsten Tick der Hauptschleife): alle Platten ausser dem Startmedium; je GPT-Partition
   (ESP/Basisdaten, bei Platte ohne GPT die ganze Platte) wird als FAT32 eingehaengt (Buchstabe von Z abwaerts).
   Ein System gilt als gefunden, wenn dort `KERNEL.BIN` oder `EFI\WIN95OS` liegt und `WIN95OS\LIVEMEDIUM.DAT`
   fehlt (andere Live-Medien werden nicht angeboten). Nicht gefundene Partitionen werden wieder ausgehaengt;
   gefundene beim Schliessen (ausser, der Nutzer hatte sie selbst eingehaengt).
2. **Aktionen** je gefundenem System:
   - Startprotokoll anzeigen (BOOTLOG.TXT, letzte Zeilen; nur lesen)
   - Dateisystem pruefen (Scandisk auf dem gewaehlten Laufwerk; nur lesen). Repariert wird NUR, was angehakt ist;
     Hinweis zu Querverweisen (eine der beiden Dateien verliert Daten) steht dauerhaft im Fenster.
   - Systemdateien erneuern: KERNEL.BIN(+SUM), BOOTX64.EFI, BOOTMGR.EFI vom Medium, SETBOOT.REQ. Der alte Kernel
     wird vorher nach `\WIN95OS\REPARATUR\KERNEL.ALT` kopiert (schlaegt das fehl: Abbruch, nichts veraendert).
   - Boot-Eintrag neu anlegen: wie oben ohne Kernel.
   - Sicherung zurueckspielen: `\WIN95OS\SICHERUNG` (wie Bootmanager-Rettungsmenue).
   - Einstellungen zuruecksetzen: gleiche Liste wie der Bootmanager (+ BSCHIRM.DAT), Kopien in `\WIN95OS\ZURUECKGESETZT`.
   Jede Aktion mit Veraenderung zeigt zuerst einen Text, was genau passiert; danach ein Ergebnis mit allen
   Erfolgen UND Fehlern. Nach dem Kopieren werden Pruefsummen gegen die .SUM-Dateien geprueft und das Ergebnis genannt.
3. **Bewusst nicht enthalten:** Konten/Passwoerter aendern oder umgehen.

## Begleitende Aenderungen
- `vfs_laufwerk_fat32_aktivieren()` (vfs.c/.h): macht ein Laufwerk fuer scandisk aktiv.
- `timer_lebenszeichen()` in scandisk.c (Verzeichnis-/Clusterschleifen), installer_boot.c (Kopier-/Pruefsummenschleife)
  und reparatur.c: lange Vorgaenge loesen die Notbremse (3 s ohne Lebenszeichen) nicht mehr aus.
- `installer_bootfaehig_machen()`: vorhandene Zieldateien/SETBOOT.REQ werden vor dem Anlegen geloescht
  (sonst entstanden bei einer Reparatur doppelte Verzeichniseintraege).
- **ATA-Treiber (kernel/ata.c), echter Fehler gefunden:** beim abwechselnden Lesen von einer und Schreiben auf eine
  andere IDE-Platte am selben Kanal (Master/Slave) gingen Befehle verloren — Sektoren blieben ungeschrieben
  (Nullen), ohne Fehlermeldung. Beim Kopieren von C: (4,5 MB KERNEL.BIN) auf eine zweite Platte waren ~3000 Sektoren
  Null. Ursache: nach dem Laufwerkswechsel wurde weder 400 ns gewartet noch BSY des neuen Laufwerks abgewartet
  (ebenso nach FLUSH). Fix: Delay + BSY-Wait nach Laufwerkswahl, Befehl und FLUSH. In QEMU (Maschine pc, zwei IDE-Platten)
  danach bitgleich. Betrifft auch den Installer auf IDE-Hardware; AHCI/NVMe/USB sind ein anderer Pfad.

## Getestet (QEMU, Maschine pc, Live-Image + zweite Platte als "installiertes System")
Suche, Startprotokoll, Scandisk (fehlerfrei), Einstellungen zuruecksetzen, Sicherung zurueckspielen, Systemdateien
erneuern (KERNEL.ALT bitgleich zum alten Kernel, neuer Kernel bitgleich zum Medium), Boot-Eintrag neu anlegen.
**Nicht getestet:** Mausbedienung der Knoepfe (die Testlaeufe haben die Zustaende per Testcode angesteuert),
Scandisk-Reparatur mit echten Fehlern, Echt-Hardware, Systeme auf USB/NVMe/AHCI-Platten.

## Stand v0.3.2 (23.12.2026): Wiederherstellung und Reparatur zusammengelegt
- Boot-Manager: ein Menue "Wiederherstellung" (Menue "Reparatur..." und Taste P entfallen).
- System: ein Programm "Wiederherstellung" mit "Dieses System" und "Andere Installation"; "Win95OS Reparatur" entfaellt.
- "EFI + exFAT": Dateien unter \EFI werden auf der EFI-Partition gelesen und geschrieben, alles andere auf exFAT.
- Sicherung in 64-KB-Bloecken; neu: Zurueckspielen im laufenden System.
- In QEMU geprueft; nicht auf echter Hardware.
