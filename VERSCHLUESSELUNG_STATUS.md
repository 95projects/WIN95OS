# Geraeteverschluesselung (0.18.0, Tresor ab 0.19.0)

Festplatten-Applet > Partition waehlen > "Verschluesselung...". Freiwillig, jederzeit wieder entfernbar.

## Umfang
- Stufe 1+2: Datenpartitionen und USB-Sticks (FAT32, 512-Byte-Sektoren, >= 32 reservierte Sektoren). Die ESP der Systemplatte bleibt unverschluesselt.
- Stufe 3: C: ist die ESP (kernel.bin, Programme, Daten auf einer FAT32-Partition, die die Firmware lesen muss) und kann daher NICHT verschluesselt werden. Stattdessen: Tresor (siehe unten).

## Technik
- AES-256-XTS je 512-Byte-Sektor (Tweak = partitionsrelative Sektornummer). Eigene Implementierung (kernel/gkcore.h), gegen FIPS-197 und Python `cryptography`/hashlib geprueft; nicht extern auditiert.
- 64-Byte-Volumenschluessel in bis zu 3 Slots (Kennwort, Schluesseldatei, Wiederherstellungsschluessel), je mit PBKDF2-HMAC-SHA256 (200000 Runden, eigener Salt) abgeleitet.
- Kopf (2 Kopien) + Journal in Sektoren 16..24 (Luecke zwischen Bootsektor und FAT). Umwandlung in 896-Sektor-Stuecken mit CRC-Journal: Stromausfall mitten drin ist fortsetzbar.
- Transparenter Hook in ata_read/write_sectors; gesperrte oder teilweise umgewandelte Laufwerke blockieren Schreiben. Umwandeln nur ausgehaengt.
- Wiederherstellungsschluessel: 8 x 6 Ziffern (jede durch 11 teilbar). Schluesseldatei: 64 Zufallsbytes, Geheimnis = SHA-256.

## Getestet
- PC: Standardvektoren, Python-Gegenprobe, 60 zufaellige Stromausfall-Laeufe (ver-/entschluesseln), Vorabpruefungen (tools/gk_test.c, gk_test.py).
- QEMU (Kernel-Selbsttest, entfernt): formatieren, verschluesseln, Rohsektor verschluesselt, sperren (Mount scheitert), falsches Kennwort, entsperren, lesen/schreiben, entschluesseln, Unterordner.

## Nicht getestet
- Fenster-UI, echte Hardware/USB-Sticks, Stromausfall auf echten Geraeten, Geschwindigkeit (Software-AES, kein AES-NI), Zufallsquelle ohne RDRAND (Fallback schwaecher).
- Entsperren/Einrichten blockiert die Oberflaeche ca. 0,5-3 s.

## Tresor (0.19.0, Stufe 3 in der gewaehlten Form)
Festplatten > Tresor... Optional; ohne Datei C:\TRESOR.W95 passiert nichts.
- Container-Datei auf C: (36 MB bis 4000 MB; Oberflaeche: 64/256/1024 MB), wird als virtuelles Laufwerk 64 (kernel/tresor.c) eingebunden, FAT32 darin, Schutz durch dieselbe Geraeteverschluesselung wie oben (Kennwort/Schluesseldatei/Wiederherstellungsschluessel).
- Beim Start oeffnet sich das Entsperren-Fenster, wenn ein Tresor existiert; Schliessen ueberspringt es.
- Lage der Datei (Cluster-Laeufe) wird beim Binden gelesen; alle ~200 Hauptschleifen prueft tresor_tick(), ob der Verzeichniseintrag unveraendert ist. Wird die Datei geloescht/verschoben/ersetzt, wird der Tresor sofort gesperrt und abgekoppelt (damit nie in fremde Cluster geschrieben wird). Defrag verschiebt die Datei nicht.
- Grenzen: mind. 36 MB (FAT32 braucht >= 65525 Cluster); C: muss mind. Tresorgroesse + 16 MB frei haben; unverschluesselt bleiben Kernel, Programme und alles ausserhalb des Tresors; wer den Rechner physisch hat, koennte den (unverschluesselten) Kernel austauschen (kein TPM/Secure-Boot-Schutz).
- QEMU-Test (entfernt): anlegen, einrichten, verschluesseln, sperren (Mount scheitert), falsches/richtiges Kennwort, Datei schreiben/lesen, kein Klartext im Container, nach Sperren/Entsperren noch da, Container-Datei loeschen -> abgekoppelt.
- Nicht getestet: Fenster (Anlegen-Seite, Start-Fenster, Button), echte Hardware, grosse Tresore (Anlegen schreibt die ganze Datei und blockiert die Oberflaeche), Tresor auf Live-Stick (Schreibschutz-Fall von C: wird nicht erkannt).
