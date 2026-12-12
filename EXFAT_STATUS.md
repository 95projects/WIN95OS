# exFAT (Stand 26.11.2026)

Treiber: `kernel/exfat.c` / `exfat.h`, umgesetzt nach der von Microsoft 2019 veroeffentlichten exFAT-Spezifikation.
Rechtliches: in einigen Laendern (z. B. USA, etwa bis 2028) bestehen Microsoft-Patente auf Teile von exFAT; das
europaeische Patent EP 1 677 214 ist erloschen. Nutzung auf eigenes Risiko (Hinweis auf der Webseite).

## Kann
- Einhaengen (Bootsektor "EXFAT   " wird in `vfs_laufwerk_mounten()` erkannt - also ueberall: interne Platten, USB-Sticks
  (MBR-Typ 0x07 und GPT), SD-Karten, Installer).
- Lesen, Schreiben, Anlegen von Dateien und Ordnern, Loeschen, Umbenennen, Kuerzen (Windows: SetEndOfFile).
- Dateien ueber 4 GB: VFS-Positionen und -Groessen sind jetzt 64 Bit (`vfs_seek(int64)`, `vfs_tell()`/`vfs_groesse()`
  liefern int64; `vfs_dirent.groesse`). Windows: SetFilePointer(Ex), GetFileSizeEx, OVERLAPPED-Offset (High-Teil),
  FindFirstFile/GetFileAttributesEx (nFileSizeHigh). Linux: lseek, pread64, stat-Groesse.
- Eigene Programme (SYS_READDIR/SYS_STAT) bekommen unveraendert den alten 268-Byte-Aufbau (`VFS_DIRENT_BENUTZER`).
- Formatieren (`exfat_formatieren()`): Clustergroesse wie Windows (bis 256 MB 4 KB, bis 32 GB 32 KB, sonst 128 KB),
  Grossschreib-Tabelle fuer ASCII + Latin-1.
- Bis zu 8 Laufwerksbuchstaben gleichzeitig (vorher 4).
- `vfs_laufwerk_dateisystem()` ("FAT32"/"exFAT"/"NETZ") und `vfs_max_dateigroesse()` (FAT32: 4 GB - 1, sonst unbegrenzt) -
  Grundlage fuer das Aufteilen grosser Dateien nur auf FAT32.

## Geprueft
- Am Rechner gegen exfatprogs (fsck.exfat): Formatieren 2 MB bis 100 GB, 40 Dateien mit langen Namen in einem Ordner
  (Ordner waechst ueber Clustergrenzen), 5-MB-Datei in 1-MB-Schritten, Umwandlung zusammenhaengend -> FAT-Kette,
  Loeschen, Umbenennen, Kuerzen, Datei mit Position ueber 4 GB, Luecken werden mit Nullen gefuellt. Alles "clean".
- Mit mkfs.exfat (Linux) formatierte Datentraeger werden gelesen und beschrieben.
- QEMU: USB-Stick (MBR, Typ 0x07, von Linux formatiert) wird als D: eingehaengt; dir, type, mkdir, copy, ren, del in der
  Eingabeaufforderung; danach fsck.exfat "clean".

## Fruehere Vereinfachungen (Stufe 3 behoben)
- Sektoren 512 bis 4096 Byte (Bootsektor-Feld), Partitionen auch ueber 2 TB (64-Bit-LBA in der ganzen Plattenschicht).
- Namen: Latin-1 1:1; Zeichen ab 256 erscheinen als '_' und werden beim Suchen darauf abgebildet (oeffnen, umbenennen,
  loeschen moeglich). Grossschreib-Tabelle des Datentraegers wird benutzt.
- ValidDataLength echt: Vergroessern ohne Beschreiben, dahinter liest man Nullen.
- TexFAT (zwei FATs): die aktive FAT/Bitmap wird benutzt (mangels Werkzeug nicht mit echtem TexFAT geprueft).
- Kuerzen/Verlaengern auf FAT32 und exFAT (SetEndOfFile, ftruncate).
- Verschieben zwischen Ordnern, Attribute, Zeitstempel (Erstellt/Zugriff) auf beiden Dateisystemen.

## Installationsart "EFI + exFAT" (Stufe 2, 21.11.2026)
- Installer-Schritt "Partitionierungsmethode" (nach "Art"/"Groesse"): Standard = eine FAT32-Partition (wie bisher) oder
  EFI-Partition + exFAT-Partition. Expertenmodus: Standard -> Groesse der FAT32-Partition; EFI + exFAT -> beide Groessen
  (EFI mind. 33 MB, Standard 100 MB; exFAT mind. 64 MB). Ganze Platte oder freier Bereich, alles DE/EN.
- Aufteilung: EFI-Partition (FAT32, "EFI") nur mit \EFI\BOOT\* und \EFI\WIN95OS\* (Loader, Bootmanager, .SUM, .CFG);
  exFAT-Partition ("WIN95OS") mit KERNEL.BIN/KERNEL.SUM, WIN95OS, Programme, Pakete, Daten, Benutzer, LINUX.00x.
- Loader (boot/bootx64.c): findet auf der EFI-Partition kein \kernel.bin -> sucht auf demselben Datentraeger eine
  exFAT-Partition mit \kernel.bin und liest von dort (boot/exfat_efi.h: kernel/exfat.c als EFI_FILE_PROTOCOL, nur lesend).
  boot_info: boot_part_guid = exFAT-Partition (C:), esp_part_guid = EFI-Partition (neu, am Ende der Struktur).
- Kernel: haengt C: (exFAT) ein, die EFI-Partition als D:. Pfade "C:\EFI\..." werden auf D: umgeleitet
  (vfs_esp_umleitung_setzen), damit Anzeige-, Wiederherstellungs- und Sicherungscode unveraendert funktionieren.
  Haengt man D: aus, endet die Umleitung.
- Bootmanager: bindet exFAT-Partitionen beim Start als Laufwerke ein (Liste, Shell) - nur lesend. Funktionen, die auf
  C: schreiben muessten (z. B. "Letzte funktionierende Version" zurueckspielen), melden dort einen Schreibfehler.
- Geprueft (QEMU): Installation auf leere 1-GB-Platte (EFI 100 MB + exFAT 800 MB, Expertenmodus), Start von dieser
  Platte allein (Rueckfallpfad und Boot-Eintrag), fsck.exfat danach "clean". Standard + Expertenmodus (FAT32 900 MB)
  ebenfalls installiert und gestartet.

## Teile-Logik
- Browser-Downloads (dl.c) schneiden nur noch auf FAT32-Zielen in 2-GB-Teile; auf exFAT/Netzlaufwerken am Stueck.
- Kopieren (Explorer, copy): Datei > 4 GB auf ein FAT32-Ziel wird vorher abgelehnt (Hinweis), statt bei 4 GB abzubrechen.
- LINUX.000, .001 ... (Abbild der Linux-Schicht) ist ein Abbildformat und bleibt unabhaengig vom Dateisystem.

## Nebenbei behoben (FAT32)
- FAT-Sektor-Zwischenspeicher (fat32.c) war nur nach LBA geschluesselt: zwei FAT32-Partitionen auf verschiedenen
  Platten mit gleichem Start (z. B. beide bei 1 MB) bekamen gegenseitig ihre FAT-Sektoren -> zerrissene Cluster-Ketten
  beim Kopieren zwischen ihnen. Jetzt mit Laufwerk im Schluessel (ebenso der zuletzt geschriebene FSInfo-Wert).

## Stufe 3 (21.11.2026)
- Festplattenverwaltung (Systemsteuerung > Festplatten): Formatieren als FAT32 oder exFAT (Auswahl im Bestaetigungsfeld;
  Vorauswahl wie Windows: bis 32 GB FAT32, darueber exFAT). Die Auswahlzeile zeigt das Dateisystem der Partition.
  Keine 2-TB-Grenze mehr; FAT32 auf groesseren Partitionen nutzt hoechstens 2 TB (Hinweis).
- diskpart (Eingabeaufforderung und Bootmanager): `format fs=exfat|fat32 [label=..] [quick]`, ohne fs wie Windows;
  `list partition` mit Spalte FS, `detail partition` mit Dateisystem. Im Bootmanager schreibt exFAT-Formatieren ueber
  diskparts Plattenzugriff (eingebundene exFAT-Laufwerke bleiben dort nur lesbar).
- Rufus/fmifs FormatEx: "exFAT" wird formatiert (vorher Fehler).
- GetVolumeInformation / NtQueryVolumeInformationFile: echtes Dateisystem ("exFAT"/"FAT32"), Bezeichnung (exFAT aus dem
  Stammordner) und Seriennummer vom Kern (w95k_Volume).
- VFS: Positionieren hinter das Dateiende ist erlaubt (Windows/Linux); Schreiben fuellt die Luecke, Lesen liefert 0 Byte.
  Vorher wurde begrenzt: "Datei vorbelegen" (SetFilePointerEx + SetEndOfFile) ergab eine 0-Byte-Datei.
- Eigene Programme: `file_seek64()`/`file_groesse64()` (w95lib); VM (Abbilder beliebiger Groesse auf exFAT), Archiv und
  Video benutzen sie. Sicherung: Groessen 64 Bit, Dateien ueber 4 GB auf FAT32-Ziel werden ausgelassen statt Abbruch.
- Gemeinsame Hilfen: `mkfs_formatieren()` (FAT32/exFAT), `mkfs_dateisystem_erkennen()`, `vfs_laufwerk_bezeichnung()`.
- Geprueft (QEMU, danach fsck am Rechner "clean"): diskpart legt auf einer 40-GB-Platte 3 Partitionen an, formatiert
  exFAT 2 GB, FAT32 1 GB, 36,9 GB ohne fs (= exFAT), Festplattenverwaltung formatiert 36,9 GB als FAT32 (32-KB-Cluster),
  Kopieren/Umbenennen/Verschieben/Attribute dort; Windows-Testprogramm: GetVolumeInformation fuer FAT32/exFAT richtig,
  5-GB-Datei auf exFAT (SetFilePointerEx + SetEndOfFile + WriteFile), Inhalt geprueft.

## Erledigt seit Stufe 3 (21.-26.11.2026)
- 4Kn-Datentraeger (4096 Byte je Sektor): GPT, NVMe, USB-Massenspeicher, diskpart, Installer, Bootmanager.
- Geraeteverschluesselung auf exFAT; Netzwerkordner mit 64-Bit-Groessen; Schreiben auf exFAT im Bootmanager.

## FAT32-Annahmen im System (26.11.2026)
Durchgesehen: alle Stellen, die am VFS vorbei auf fat32.c zugreifen, und alle Nutzer der 32-Bit-Groesse `vfs_dirent.size`.
Das VFS selbst hatte fuer jede oeffentliche Funktion schon einen exFAT-Zweig; gefehlt hat die Verwaltung drumherum.
Behoben:
- Schreibschutz/Selbsttest beim Start galten nur fuer FAT32: der FAT32-Treiber hat EINEN globalen Schalter. Bei einer
  exFAT-C: pruefte der Selbsttest die EFI-Partition (D:), und der Startschutz ("C: ist nicht sicher das Startmedium")
  griff auf C: nicht. Jetzt: exFAT kennt Schreibschutz je Datentraeger (`exfat_nur_lesen_setzen`), dazu
  `vfs_laufwerk_beschreibbar()`, `vfs_laufwerk_schreibschutz()` und `vfs_selbsttest_schreiben()` (VFS-Selbsttest:
  Anlegen, 8 KB schreiben, lesen, vergleichen, loeschen). Auch bei einer FAT32-C: pruefte der Selbsttest die EFI-Partition,
  sobald diese als D: eingehaengt war; jetzt wird vorher ausdruecklich C: aktiviert.
- "C: beschreibbar?" (Anmeldung/Konten beim Start, Startprotokoll, Sicherung, Wiederherstellung, Reparatur,
  Hardwarebericht, Systemanzeige) fragte `fat32_write_enabled()` - jetzt `vfs_laufwerk_beschreibbar('C')`.
- ScanDisk und Defrag arbeiten auf dem gerade aktiven FAT32-Zustand. Bei einer exFAT-C: waere das die EFI-Partition
  gewesen (Defrag haette dort Cluster mit den Startdateien verschoben). Jetzt aktivieren beide ausdruecklich C:, nach
  jeder Pause erneut (ein Lesezugriff auf ein anderes FAT32-Laufwerk haette den Zustand sonst unbemerkt gewechselt), und
  sagen bei exFAT ehrlich, dass sie nur FAT32 koennen. `vfs_laufwerk_fat32_aktivieren()` liefert bei exFAT/Netz -2
  (frueher: leerer Zustand geladen). Reparatur und `rawdir` ebenso.
- Bluetooth-Firmware von C:\ (Intel, Realtek, MediaTek) wurde direkt ueber FAT32 gelesen - jetzt ueber das VFS.
- Groessen ueber 4 GB: Explorer-Anzeige, "Groesse auf dem Datentraeger" beim Kopieren (Platzpruefung), Virenscanner
  (las weiter, zaehlte aber 32 Bit), TEMP-Summe, Videoplayer. Der Videoplayer las ueberhaupt nur bis 2 GB (32-Bit-Sprung)
  - das betraf auch FAT32-Dateien zwischen 2 und 4 GB.
- Texte: Systemanzeige ("exFAT schreibbar"), SD-Karten ("kein FAT32/exFAT erkannt"), Hilfe (ScanDisk/Defrag FAT32 und exFAT,
  Verschluesselung auch exFAT).
- **Schwerer Fehler (behoben): grosse Lese-/Schreibaufrufe von Programmen.** exfat_lesen/roh_schreiben gaben bei ganzen
  Sektoren den Puffer des Aufrufers direkt an den Plattentreiber. Liegt der im Adressraum eines Windows- oder
  Linux-Programms, ist er physisch nicht zusammenhaengend; die NVMe-PRP-Berechnung (und DMA allgemein) nimmt das aber an.
  Folge: falsche Daten (Rufus schrieb seine 1,3-MB-Sprachdatei mit einem WriteFile - auf der Platte standen fast nur
  Nullen, Rufus brach mit "locale data is missing" ab). FAT32 liest/schreibt immer ueber einen Kern-Puffer (lauf_puf)
  und war nicht betroffen. Jetzt geht auch exFAT ueber einen 32-KB-Zwischenpuffer je Datentraeger (`zwischen`).
  Dateien, die Programme auf einer exFAT-C: vorher in grossen Bloecken geschrieben haben, koennen beschaedigt sein.
- Defrag: der Hinweis aus der Hintergrundaufgabe erschien nicht; die exFAT-Meldung steht jetzt im Defrag-Fenster, und
  bei exFAT kommt die Warnung "verschiebt Daten" gar nicht erst.
Geprueft (QEMU, Installation "EFI + exFAT" vom neuen Live-Image auf NVMe, 26.11.2026): Selbsttest beim Start bestanden,
Konto mit Kennwort angelegt, nach Neustart Anmeldung; Kopieren FAT32 -> exFAT (rufus.exe, 45-MB-ISO, Kernel) bitgleich;
Rufus von C: startet (vorher Abbruch, siehe oben); Linux: dd 160 MB in 1-MB-Bloecken nach /host, md5 gleich, Kopie ins
Linux-Dateisystem (LINUX.00x auf exFAT) gleich; Paket LINUXTEST installiert und gestartet; ScanDisk/Defrag melden exFAT
und aendern nichts; TEMP leeren; Arbeitsplatz. Danach am Rechner: fsck.exfat und fsck.vfat (EFI-Partition) sauber.
(ScanDisk/Defrag auf exFAT: siehe naechster Abschnitt.) Bleibt bewusst: Eigene Programme (.ELF, SYS_STAT/SYS_READDIR) sehen die Groesse 32 Bit
(ueber 4 GB: 0xFFFFFFFF) - der Aufbau ist fest; Windows- und Linux-Programme bekommen 64 Bit.

## ScanDisk und Defrag auf exFAT (26.11.2026)
Code: `kernel/exfat_werkzeuge.inc` (in exfat.c eingebunden, Zugriff auf die Interna), Aufrufe in scandisk.c
(`scandisk_pruefen_exfat`, Art SCANDISK_EXFAT), defrag.c (`defrag_ausfuehren_exfat`), programme.c, reparatur.c.
- Pruefen (liest nur): Bootbereich (Pruefsumme Sektor 11, Vergleich mit der Sicherung ab Sektor 12), Ketten von
  Stammordner, Belegungstabelle und Gross/Klein-Tabelle, jeder Verzeichnissatz (Folgeeintragszahl, Namenseintraege,
  Satzpruefsumme, Gueltige Laenge <= Laenge), jede Datei-Kette (ungueltiger Cluster, Querverweis, Kette zu kurz/zu lang;
  bei NoFatChain der zusammenhaengende Bereich), zum Schluss Belegungstabelle gegen tatsaechlich benutzte Cluster
  (verloren / benutzt-aber-frei; je Art hoechstens 16 Einzelbereiche, der Rest als ein Sammelproblem). Ordnertiefe bis 32.
- Reparieren: jede Reparatur prueft vorher, ob der Eintrag noch der gemeldete ist (Name, erster Cluster), und
  verweigert, wenn seit der Pruefung irgendetwas auf den Datentraeger geschrieben wurde (`exfat_schreibzaehler`).
  Verlustfrei: Belegungstabelle, Pruefsummen, Kettenlaenge (Datei wird auf die vorhandene Kette gekuerzt bzw. die
  ueberzaehligen Cluster freigegeben), Gueltige Laenge, Bootsicherung. Mit Verlust (eigene Warnung vor dem
  Ausfuehren): Querverweis (eine Datei wird an der gemeinsamen Stelle abgeschnitten) und beschaedigter Eintrag (wird
  entfernt).
- Defrag: verschiebt fragmentierte Dateien in einen freien zusammenhaengenden Bereich: Ziel in der Belegungstabelle
  reservieren -> kopieren und zuruecklesen/vergleichen -> sync -> Eintrag auf NoFatChain mit neuem ersten Cluster ->
  alte Cluster freigeben -> sync. Ein Abbruch dazwischen hinterlaesst hoechstens belegte, unbenutzte Cluster (ScanDisk:
  "verloren"), nie eine falsche Datei. Ordner, geoeffnete Dateien und C:\TRESOR.W95 bleiben liegen ("Uebersprungen").
- FAT32-Teil unveraendert.
Geprueft (Rechner, tools/exfat_werkzeug_test.c gegen kernel/exfat.c, danach fsck.exfat -n): Schaeden Belegung frei/
belegt, Satzpruefsumme, Gueltige Laenge, Querverweis, kaputter Satz, Bootbereich, Kette zu kurz - nach der Reparatur
jeweils 0 Probleme und fsck sauber, verlustfreie Faelle mit unveraenderten Dateiinhalten. Defrag: vier fragmentierte
Dateien zusammenhaengend, Inhalte gleich, zweiter Lauf verschiebt nichts. Kopie der QEMU-Installation: 0 Probleme,
eingebauter Schaden erkannt, Defrag 3 Dateien / 6573 Cluster, alle 221 Datei-Pruefsummen gleich, fsck sauber.
Geprueft im System (QEMU, Installation "EFI + exFAT", neuer Kernel per Update): vorher am Rechner zwei Cluster als
belegt markiert -> ScanDisk meldet "VERLOREN: Verlorene Cluster ab 127759 (2 Cluster)", Reparatur 1 von 1, erneute
Pruefung ohne Befund. Defrag: 221 Dateien geprueft, 3 verschoben (6577 Cluster), zweiter Lauf 0; nach Kernel-Update
erneut 2 Dateien (die neu kopierten Kerneldateien). Danach am Rechner: fsck.exfat sauber, Datei-Pruefsummen aller 221
Dateien unveraendert (ausser den absichtlich ersetzten Kerneldateien und Hardware.log), verschobene KERNEL.BIN bitgleich
mit dem Bau. Die Reparatur-Umgebung ("Dateisystem pruefen") benutzt dieselbe Pruefung.

## FAT32-Pruefung (Stufe 3)
Behoben: Cluster bis 64 KB (Verzeichnisse blockweise), mkfs mit Windows-Clustertabelle (vorher feste 4 KB, ab ca. 1 TB
ungueltig), Umbenennen (Datenverlust bei Fehler, Zeitstempel, Reste langer Namen, nur Gross/Klein), Verschieben,
Attribute, Zeitstempel, Kuerzen; Ordner mit mehr als ca. 2500 Eintraegen nahmen keine neue 8.3-Datei an (Grenze zaehlte
durchlaufene Bloecke statt angehaengter Cluster); neue Ordner ohne Datum ("1980-00-00"); Kurznamen werden wie bei
Windows angezeigt (gross, klein nur mit NT-Kennzeichen; vorher immer klein); GPT-Sicherungskopf ueber 2 TB.
Eingabeaufforderung: dir mit Platzhaltern, 64-Bit-Groessen, Datum, freiem Platz, einzelne
Datei (versteckte und Systemdateien erscheinen immer, gekennzeichnet mit [H]/[S]); Anfuehrungszeichen um Pfade mit Leerzeichen bei copy/ren/move; copy in einen Ordner; ren mit neuem Namen im
Ordner der Quelle; move, attrib; Programme direkt per Name oder Pfad starten.
Bleibt (Dateisystem-Grenzen): Dateien hoechstens 4 GB - 1, Partition nutzt hoechstens 2 TB.
