# eMMC-Status (Stufe 5, Dez 2026)

**Ungetestet auf echter Hardware.** QEMU kann am x86-SDHCI keinen eMMC-Baustein nachbilden (dessen `sd-card` ist eine SD-Karte).
Geprueft sind nur die reinen Funktionen (`tools/mmc_test.c`, Werte von Hand nach JESD84 abgeleitet) und dass der SD-Weg unveraendert funktioniert.

## Was es ist
Der fest eingebaute eMMC-Speicher (z. B. 64 GB beim LattePanda IOTA) wird ueber `kernel/sdhci.c` angesprochen, kein zweiter Treiber.
Er erscheint als Blockgeraet `mmc0` und als Treibereintrag "eMMC-Speicher" (Status: ungetestet auf echter Hardware), nur die Nutzdaten-Partition.
Win95OS startet von USB oder NVMe, nie von der eMMC. Der Treiber formatiert und partitioniert nie selbst; was geschrieben wird, entscheidet der Nutzer.

## Erkennung (Sonde, keine PCI-ID)
1. CMD0, dann der bisherige SD-Weg (CMD8, ACMD41).
2. Antwortet das Geraet weder auf CMD8 noch auf CMD55/ACMD41, folgt der MMC-Weg: CMD0, CMD1 (Sektormodus-Bit, wiederholen bis Busy frei, Zeitgrenze), CMD2, CMD3 (eigene RCA 1), CMD9, CMD7.
3. Groesse aus EXT_CSD (CMD8 mit 512-Byte-Datenphase, SEC_COUNT Byte 212..215); der Datenpfad ist derselbe wie bei SD (`daten_transfer`, nur die Kommandonummer ist Parameter).
4. Slottyp "eingebaut" (Capabilities Bits 31:30 = 01): einmal beim Start einrichten, in `sdhci_tick()` nie auf Entnehmen pruefen. Zeigt der Controller keinen Slottyp und keinen Kartenkontakt, wird einmal still auf eingebauten MMC geprueft; nur ein Erfolg zaehlt.
5. Spannungsauswahl wie bisher (hoechste gemeldete Spannung). Dabei wurde ein vorhandener Fehler behoben: die Registercodes fuer 3,3 V und 1,8 V waren vertauscht (Controller mit beiden Spannungen waren nicht betroffen).

## Busbreite und Takt
Start 1 Bit, 400 kHz. Danach Stufen (bei Fehler Rueckfall auf die naechste, Anzeige hinter "Details >>"):

| Stufe | Bus | Takt |
|---|---|---|
| 0 | 8 Bit (wenn der Controller es meldet, sonst Stufe 1) | High-Speed (CMD6 HS_TIMING, bis 52 MHz) |
| 1 | 4 Bit | High-Speed |
| 2 | 4 Bit | 20 MHz |
| 3 | 1 Bit | 20 MHz |

Jede Umschaltung (CMD6, Status-Pruefung auf SWITCH_ERROR) wird durch erneutes Lesen des EXT_CSD abgesichert, High-Speed erst danach. **HS200/HS400 (1,8 V, Tuning) und DDR sind nicht umgesetzt.**

## Schutz
- Zuerst nur Lesen: EXT_CSD, Sektor 0 (Signatur 55AA) und Sektor 1 (GPT-Kopf). Ergebnis und Stufe stehen in der Festplattenverwaltung hinter "Details >>".
- Schreiben wird abgelehnt, sobald am Baustein ein Fehler gezaehlt wurde. Der erste Schreibtest gehoert auf eine vom Nutzer benannte Partition.
- Boot1, Boot2 und RPMB werden nie angesprochen; PARTITION_CONFIG wird nach dem Einrichten auf den Nutzdatenbereich gestellt.

## Einbindung
Laufwerksnummer 32..35 wie bei SD (`ata.c` leitet an sdhci weiter); Blockgeraet `mmcN` erscheint damit in Installer, Diskpart, Festplattenverwaltung und Geraete-Manager ohne Sonderweg. C: wird beim Start vor der sdhci-Sonde eingehaengt, die Reihenfolge bleibt.

## Offen
- Kein Hardware.log vorhanden: ob der IOTA-Controller als SDHCI (prog_if 0/1) auftaucht, ist nicht geprueft. Bei prog_if 2 oder fehlendem Controller: erst klaeren, dann weiterbauen. Es wurden keine PCI-IDs geraten.
- Echte Hardwarepruefung von Erkennung, Busbreite, High-Speed und Schreiben steht aus.
