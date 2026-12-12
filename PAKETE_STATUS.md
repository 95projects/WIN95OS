# Installierte Programme (Pakete) — Stufe 1

Neben den portablen `.ELF` gibt es das Paketformat `.PKG`.

- Ordner fuer installierte Programme: `C:\PROGRAMME(Ix64)` (Konstante `PAKET_ORDNER` in kernel/paket.h; Schreibweise "PROGRAME" aus der Anfrage wurde als Tippfehler gelesen — Aenderung = eine Zeile).
- Markierung in Listen: " (Ix64)".
- Ein Paket kann mehrere .ELF enthalten, optional eigene Dateiendungen.
- Datenordner pro Programm: `C:\DATEN\<Name>` (Konvention, kein Sandkasten). Spielstaende/Rekorde (sp_hi_*) landen dort, wenn installiert.
- Paket bauen: `build/pkgbau OUT.PKG MANIFEST.INF quelle[=ziel] ...` (Beispiele: paket/*.inf).
- Mitgelieferte Pakete: `C:\Pakete\FAHRZEUG.PKG`, `BEISPIEL.PKG`. Doppelklick im Explorer oeffnet den Installer.
- Entfernen: Software-Fenster -> Entfernen.

## Stufe 2 (0.13.0)
- Startmenue "Programme": neue Untermenues "Installierte Programme" (Pakete) und "Portable Programme" (alle .ELF aus \Programme, alphabetisch, Name ohne .ELF). Wird beim Aufklappen frisch gelesen; ab 16 Eintraegen mehrere Spalten (max. 48).
- Installer: Versionsvergleich (neuer / gleich / aelter, rein beschreibend), Knopf "Aktualisieren" / "Neu installieren" / "Ersetzen", Haekchen "Verknuepfung auf dem Desktop anlegen".
- Entfernen: Desktop-Verknuepfungen auf Programme des Pakets werden mit entfernt.
- Software-Fenster ist auch in der Systemsteuerung (Symbol "Software").

## Stufe 3 (0.15.0)
- Paketformat Version 2 (Version 1 bleibt lesbar): Dateien werden mit LZSS gepackt, wenn das mindestens 5 % spart (Fahrzeug 3D: 96 KB -> 51 KB); am Ende steht eine SHA-256 ueber das ganze Paket. Der Installer prueft sie und zeigt sie unter "Details >>".
- Rechte werden vom Kernel erzwungen (kernel/rechte.h, elf.c, syscall.c, syscall_gui.c) fuer Programme aus C:\PROGRAMME(Ix64):
  - Manifest "Symbol=DATEI.PNG": Bilddatei im Paket (PNG, BMP, JPEG oder GIF, am besten quadratisch) als Symbol der Paketprogramme in Schnellstart und Desktop (kernel/pe_icon.c, Dekoder des Browsers, Skalierung auf 32x32 / 16x16, Alpha an/aus). Die Datei muss im Paket liegen (sonst "Dateitabelle..." beim Pruefen). Ohne Symbol= zeigen Windows-Pakete das Symbol aus der .EXE (auch PNG-Symbole), alle anderen das allgemeine Programmsymbol.
  - Manifest "Rechte=": Dateien, Netzwerk, Mikrofon, Kamera (andere Woerter nur Anzeige; "Keine" = nichts davon).
  - Ohne "Dateien": Zugriff (Oeffnen, Anlegen, Loeschen, Verzeichnis lesen) nur im eigenen Programmordner, im eigenen Datenordner C:\DATEN\<Name> und auf die beim Start uebergebene Datei. Relative Pfade, "/" und ".." werden abgelehnt.
  - Ohne Netzwerk / Mikrofon / Kamera: die Systemaufrufe dafuer melden "nicht vorhanden" bzw. Fehler.
  - Portable .ELF (\Programme) sind nicht eingeschraenkt.
  - Eine Ablehnung steht nur im Konsolenprotokoll (kein Fenster), das Programm sieht einen Fehler.
- pkgbau packt, rechnet SHA-256, prueft jedes gepackte File per Gegenprobe; tools/pkg_test.c prueft SHA-256-Pruefwerte, Packen/Entpacken, Fuzzing.
- Hilfetexte sind jetzt auch englisch (programme.c, hilfe_text_en).

## 0.16.0: Fahrzeug-Mods und Installer
- Fahrzeug 3D laedt eigene Fahrzeuge aus *.FZG (Textdatei, Schluessel=Wert) in `MOD\`: Programmordner (C:\PROGRAMME(Ix64)\Fahrzeug 3D\MOD, mit BEISPIEL.FZG, VORLAGE.TXT, LIESMICH.TXT), Datenordner (C:\DATEN\Fahrzeug 3D\MOD, bleibt bei Updates) bzw. portabel C:\WIN95OS\MOD. Leser: userlib/fz3mod.h, Test: tools/fz3_mod_test.c. Werte werden begrenzt; Karosserieform bleibt das feste Gitter.
- Setup (kernel/setup.c) kopiert zusaetzlich C:\DATEN und schreibt die Quellenliste ins Seriell-Log ("[SETUP] Quelle: ..."). Hinweis: kopiert wird, was auf dem laufenden Medium liegt (C:\Pakete, C:\PROGRAMME(Ix64), C:\DATEN).

## Grenzen (ehrlich)
- Keine Signatur: CRC32 und SHA-256 stehen im Paket selbst und schuetzen nur vor Lesefehlern, nicht vor Absicht (wer das Paket aendert, rechnet beide neu). Echtheit nur durch Vergleich der SHA-256 mit einer Herstellerangabe ausserhalb des Pakets.
- Rechte begrenzen Dateien, Netzwerk, Mikrofon, Kamera; es gibt keine Rechte fuer Fenster, Ton-Ausgabe, Zwischenablage oder Systemzeit. Keine vollstaendige Sandbox. Die Pruefung ist nur am PC (Pfadlogik) und per Build getestet, nicht auf dem Geraet.
- Virenscan nicht in den Installer integriert.
- Laufzeit in der echten Oberflaeche (Installer, Software-Fenster, Explorer, Ausfuehren) ungetestet; nur Build, Boot (QEMU) und Host-Test des Formats (tools/pkg_test.c).
- Startmenue-Untermenues und Installer-Erweiterungen (Stufe 2) nur gebaut, nicht in der echten Oberflaeche ausprobiert.

## Manifest `Wurzel=Gemeinsam` (nur Laufzeit=Linux)
Das Paketprogramm nutzt die gemeinsame Linux-Wurzel `\LINUX` (und das Abbild `\LINUX.000`) wie `linux /bin/sh`; es wird kein `C:\DATEN\<Name>\ROOT` angelegt. Beispiel: `paket/linux.inf` (LINUX.PKG).
