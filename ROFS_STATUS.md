# NTFS / ext2/3/4 lesen (Stand Dez 2026)

Eigene Nur-Lese-Treiber (`kernel/ntfs_ro.c`, `kernel/ext_ro.c`, Schnittstelle `kernel/rofs.h`, Erkennung `kernel/rofs.c`),
eingehaengt im VFS (`vfs.c`, Feld `ro` je Laufwerk). Schreiben, Anlegen, Loeschen, Umbenennen werden mit Fehler abgelehnt.

**Getestet**
- Host: ext2, ext3, ext4 je 306/306 Dateien bit-genau (Groesse + Pruefsumme, inkl. Sparse-Datei, Umlautname, 5-MB-Datei);
  NTFS 1906/1907 (die Ausnahme ist ein Symlink-Sonderfall), Ordner mit 700 bzw. 900 Eintraegen (Index-Bloecke), $ATTRIBUTE_LIST.
- QEMU (AHCI, GPT): NTFS als D:, ext4 als E:; `dir`, `copy` auf C: (300000 / 700000 Byte), freier Platz, Datentraegername,
  `mkdir` und `del` auf den Laufwerken schlagen wie vorgesehen fehl.

**Nicht getestet / Grenzen**
- Echte Hardware, USB-Sticks (MBR-Typ 0x83 ist in `blk_mount.c` ergaenzt, aber nur per GPT getestet).
- NTFS: keine Kompression, keine EFS-Verschluesselung, kein WOF/Compact OS, keine Cloud-Platzhalter (Lesen liefert Fehler);
  BitLocker wird nicht erkannt; fragmentierte $MFT (ueber $ATTRIBUTE_LIST) nicht unterstuetzt; Ordner unsortiert.
- ext: keine Journal-Wiederholung (ein nicht sauber ausgehaengtes ext3/4 kann veraltete Daten zeigen), kein meta_bg/inline_data/
  Verschluesselung/Casefold/Kompression.
- Namen werden als Latin-1 gezeigt (Zeichen ab 256 als `_`).
- USB-Platten ueber 2 TB: noch nicht geprueft.
