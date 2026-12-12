# diskpart — Partitionswerkzeug (Kernel-Shell UND Bootmanager-Shell)

Aufruf: `diskpart` (Kernel-Shell: Eingabeaufforderung; Bootmanager: Rettungsmenü `r` -> Punkt 7 Shell -> `diskpart`). `exit` beendet.

## Befehle
| Befehl | Wirkung |
|---|---|
| `list disk` / `select disk <nr>` | Platten anzeigen / wählen (Prompt zeigt `P<nr>`) |
| `detail disk` | Einzelheiten (GPT ja/nein, Systemplatte) |
| `detail partition` | Einzelheiten der gewählten Partition: Typ, Name, Größe, Start/Ende, Status (in Benutzung/frei) |
| `list partition` / `select partition <nr>` | Partitionen und freien Platz anzeigen / wählen |
| `create table` | leere GPT anlegen (nur bei Platte ohne GPT; überschreibt Anfang+Ende, Rückfrage `JA`) |
| `create partition [primary] [size=<MB>] [type=esp\|data] [name=<text>]` | im freien Platz anlegen, 1-MB-ausgerichtet; ohne `size` = größter freier Bereich |
| `format [fs=fat32\|exfat] [label=<name>] [quick]` | gewählte Partition formatieren, ohne `fs` wie Windows: bis 32 GB FAT32, darüber exFAT (Rückfrage `JA`); `list partition` zeigt die Spalte FS |
| `delete partition` | Eintrag entfernen, beide GPT-Kopien (Rückfrage `JA`) |
| `clean` | gesamte Partitionstabelle löschen (Rückfrage `JA`) |
| `assign letter=<X>` / `remove letter=<X>` | Laufwerksbuchstabe zuweisen/entfernen — **nur Kernel-Shell** |
| `list volume`, `rescan`, `help` | |

## Schutz
- Kernel: eingehängte Partitionen (auch `C:`) lassen sich nicht formatieren/löschen — erst `remove letter=`. `C:` bleibt immer eingehängt.
- Bootmanager: die eigene Systempartition und schreibgeschützte Datenträger sind gesperrt.
- Alles Zerstörerische verlangt das Wort `JA` als nächste Zeile.

## Technik
- Kern `kernel/diskpart.c` (zeilenweise Zustandsmaschine, wartet nie selbst) + `kernel/diskpart_backend.h` (Plattenliste, Ausgabe, belegt-Prüfung, assign/remove, rescan).
- Backends: `kernel/diskpart_kernel.c` (blockdev/vfs) und `boot/diskpart_efi.c` (UEFI Block-I/O; stellt `ata_read_sectors`/`ata_write_sectors` für gpt.c/mkfs_fat32.c bereit). Der Bootmanager linkt gpt.c, mkfs_fat32.c, crc32.c und diskpart.c mit EFI-Flags (Makefile, Regel `bootmgr.so`).
- Neue Funktion `gpt_partition_entfernen()` (gpt.c), Zugriffsfunktion `vfs_laufwerk_partition_lba()`.
- Bootmanager `rescan`/nach Änderungen: `ConnectController` auf allen Platten, damit neue Partitionen als Laufwerk in `vols` erscheinen (getestet).

## Getestet (QEMU)
- Bootmanager: Tabelle anlegen, 2 Partitionen, Formatieren (zu kleine Partition wird sauber abgelehnt), neues Laufwerk in `vols` (`2: DATA`), Löschen, Schutz der eigenen ESP.
- Kernel-Shell (NVMe-Testplatte): Tabelle, Partition, Formatieren, `assign letter=E`, `list volume`, `dir e:\`.

## Grenzen (ehrlich)
- Auf echter Hardware **ungetestet**. Falsche Platte gewählt = Daten weg — `list disk`/`detail disk` genau lesen.
- Nur FAT32 (Mindestgröße ca. 33 MB), nur GPT (kein MBR anlegen), nur 512-Byte-Sektoren, Platten bis 2 TB.
- Anzeige: maximal 16 Partitionen je Platte. Kein Verkleinern/Vergrößern/Verschieben, kein NTFS.
- Kernel-VFS kennt höchstens 4 gleichzeitig eingehängte Laufwerke.
- Bootmanager: gelöschte Partitionen können bis zum Neustart noch als Laufwerk sichtbar sein (Firmware-Handle bleibt).

## Nachtrag: Debug-Spiegelung und serieller Port (Fehlerbehebung)
- Seit der GUI-Hauptschleife zeichnet die Textkonsole nichts mehr (`console_sperren(1)`): serielle Debug-Zeilen wurden bisher auch im Desktop auf den Bildschirm gespiegelt und ueberschrieben unten die Taskleiste (graue/schwarze Leiste ueber die ganze Breite). `console_clear()` hebt die Sperre auf (Absturzmeldungen bleiben sichtbar).
- `serial_putc(COM1)` wartete pro Zeichen bis ~0,1 s auf ein UART, das es auf PCs ohne COM-Port nie gibt: jede Debug-Zeile (Netzwerk/DHCP) fror die GUI Sekunden ein. Nach dem ersten Timeout gilt COM1 jetzt als tot, danach kein Warten mehr.
- Nachbesserung: `console_clear()` und `console_ist_bereit()` beachten die Sperre ebenfalls. Vorher konnte ein xHCI-Neustart/Hotplug in der GUI per `console_clear()` die Sperre umgehen bzw. `xhci_debug_pause()` (6 s Warten) ausloesen. xhci.c selbst wurde nicht angefasst.

## Nachtrag 2: Leiste (jetzt wirklich), Dateisystem-Leistung, DHCP im Hintergrund
- Die Leiste war eine gelbe Debug-Zeile (`[fat32] update_fsinfo: ...`) auf schwarzem Balken ueber der Taskleiste: serielle Debugausgabe, auf den Bildschirm gespiegelt, bei jedem Dateizugriff. In QEMU nachgestellt und behoben (`console_sperren(1)` vor der GUI-Hauptschleife). ACHTUNG: in den Archiven "LeisteFix", "Aufloesungsfix", "LeisteFix2" und "MiniC-Freezefix" fehlte dieser Aufruf in kernel.c (beim Testen mit einer alten Kopie ueberschrieben) - erst dieses Archiv enthaelt ihn.
- FAT32: Clusterketten-Zeiger (`kette`) in fat32.c - read/write liefen bei jedem Aufruf die Kette vom Dateianfang ab (quadratisch). FSInfo-Freizaehler wird mitgefuehrt statt bei jedem Schreiben die ganze FAT zu zaehlen (`fi_zaehler_*`, in `fat32_set_cluster`). Geprueft: Kopien byte-identisch, fsck.fat sauber, Loeschen + Neuanlegen ok.
- Explorer-/Shell-Kopieren: 16-KB- statt 512-Byte-Bloecke.
- Netzwerk "Konfigurieren" (DHCP): eigene Hintergrund-Task (`dhcp_bg`), Desktop bleibt bedienbar, Zusatzklicks werden ignoriert. DHCP in QEMU geprueft.


## Festplattenverwaltung (grafisch)

Systemsteuerung > "Festplatten" (kernel/festplatten.c). Gleiche Bausteine und Regeln wie diskpart
(gpt.c, mkfs_fat32.c, dpb_*): 1-MB-Ausrichtung, nur 512-Byte-Sektoren, eingehaengte Partitionen
nicht formatier-/loeschbar, Systemplatte vor "Neue Tabelle"/"Tabelle loeschen" geschuetzt.
- Plattenwahl mit < >, Liste aus Partitionen und freiem Platz (ab 1 MB), Auswahl-Info, "Details >>" (LBA usw.).
- Knoepfe: Neue Tabelle, Neue Partition (Groesse in MB, leer = ganzer Bereich; Haekchen = ESP), Formatieren (FAT32, Bezeichnung),
  Loeschen, Laufwerk zuweisen/entfernen, Tabelle loeschen, Aktualisieren. Nicht moegliche Aktionen sind grau;
  ein Klick auf einen grauen Knopf fuehrt nichts aus, nennt aber den Grund in der Statuszeile.
- Formatieren, Loeschen, Tabelle loeschen, Neue Tabelle: erst nach "Ja, ausfuehren" im Fenster selbst.
- Strenger als diskpart: die Boot-Partition (ESP) der Systemplatte wird hier weder formatiert noch geloescht.
- Nicht getestet: Klicks (QEMU-Monitor-Mausklicks erreichen das OS nicht); nur Darstellung geprueft. Formatieren blockiert die
  Oberflaeche waehrenddessen (wie in der Shell).
