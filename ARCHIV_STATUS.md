# Archive (Programm ARCHIV.ELF) — Stand

Zeigt und entpackt: ZIP (auch ZIP64), 7z (LZMA, LZMA2, Deflate, Kopie, x86-BCJ; solide Archive, gepackte Verzeichnisse), GZ, TGZ / TAR.GZ, TAR, ISO 9660 (mit Joliet), FAT12/16/32-Abbilder (Diskette oder Festplatte mit MBR, lange Namen).
Lesen und (seit Dez 2026) ZIP packen. Dateien: `userlib/archiv.h` (Formatbibliothek, ohne Systemabhaengigkeit), `userprog/archiv.c` (Oberflaeche), Explorer-Doppelklick fuer `.ZIP .7Z .GZ .TGZ .TAR .ISO .IMG .IMA .FLP .VFD`.

Bedienung: Strg+O oeffnen, Enter/Doppelklick Ordner oeffnen oder Datei ansehen (Text/Hex, erste 64 KB), Rueck = hoch, Leertaste markieren, Strg+A alles markieren,
Strg+E Markierte entpacken, Strg+U alles entpacken. Ziel: `<Ordner des Archivs>\<Name des Archivs>\`. `NAME.001` liest auch .002 ... als eine Datei (bis 8 Teile).

Grenzen: keine Verschluesselung (auch kein 7z-AES), 7z ohne PPMd/BZip2/BCJ2/andere Filter, 7z-Woerterbuch max. 64 MB (bzw. Ordnergroesse), einzelne Datei aus solidem 7z/TGZ wird ab Anfang des Blocks entpackt (langsam bei grossen Bloecken), ZIP nur Gespeichert/Deflate, kein BZ2/XZ/7z/RAR, keine Rock-Ridge-Namen, keine mehrteiligen ZIPs, einzelne Dateien >= 4 GB werden uebersprungen,
Archivdatei selbst < 2 GiB je Teil, max. 20000 Eintraege. Namen werden auf Latin-1 gekuerzt (nicht darstellbare Zeichen = `_`). Pfade beim Entpacken werden bereinigt (kein `..`, keine Laufwerksangaben).
Bestehende Dateien im Zielordner werden ueberschrieben.

Getestet: Host (echte ZIP/7z/TAR/TGZ/GZ/ISO/FAT12/FAT32, CRC, beschaedigt/abgeschnitten, kleines 7z-Woerterbuch mit Umlauf) und im System (QEMU): ZIP, 7z (LZMA2+BCJ), TGZ, ISO, FAT12-Abbild - Liste, Ansehen Text/Hex, Alles entpacken, Ergebnis byte-genau.
Nicht im System getestet: GZ, 7z mit LZMA/Deflate/Kopie (Host ok), FAT32-Abbild (Host ok), Hardware, englische Texte (noch deutsch), Dateien >= 2 GiB / .001-Teile.

Beobachtet (System, nicht Archive): (1) Ein Programm mit mehr als ca. 4 MB BSS (statische Daten) startet nicht (Fenster bleibt leer), mit ca. 14 MB gibt es eine Kernel-Ausnahme im ELF-Lader. Archive legt deshalb alle grossen 7z-Tabellen per sys_alloc an. (2) Im Wurzelordner eines Images mit 512-Byte-Clustern liess sich nichts Neues anlegen.

## Packen (neues ZIP-Archiv, Dez 2026)
`userlib/zipschreib.h` (eigener ZIP-Schreiber mit eigenem Deflate: feste Huffman-Bloecke je 64 KB, 32-KB-Fenster, CRC-32, UTF-8-Namen),
Oberflaeche in `userprog/archiv.c`. Wege: Knopf "Packen..." / Strg+N (eine Datei waehlen, dann "nur diese Datei" oder "der ganze Ordner")
und im Explorer Rechtsklick auf Dateien/Ordner > "Als ZIP packen..." (auch mehrere markierte Eintraege). Vorschlag fuer das Ziel:
`<Name>.ZIP` im selben Ordner; Speichern-Dialog, Fortschritt, Esc bricht ab (das unfertige Archiv wird geloescht).
Schon gepackte Formate (JPG, PNG, MP3, ZIP ...) und Dateien, bei denen Deflate nichts bringt, werden nur gespeichert.
Grenzen: kein ZIP64 (zusammen unter 4 GB, hoechstens 16000 Eintraege), keine Verschluesselung, keine dynamischen Huffman-Tabellen
(Packrate etwas schlechter als zip -6), kein Hinzufuegen zu einem bestehenden Archiv.
Getestet: Host (`tools/zipschreib_test.c`: unzip -t und Python zipfile, byte-genau; Grenzfaelle 0 B, 64 KB, 128 KB, Zufallsdaten,
Umlaut-Namen) und im System (QEMU): Ordner mit Unterordnern ueber den Explorer gepackt, ZIP auf dem Host mit unzip -t geprueft, entpackt
und mit den Originalen verglichen - identisch.
