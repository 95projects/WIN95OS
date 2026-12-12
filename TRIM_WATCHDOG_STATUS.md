# TRIM und Watchdog - Stand Dez 2026

## TRIM (SSD)
- Nur auf Befehl: `trim <laufwerk>` in der Eingabeaufforderung oder Festplattenverwaltung > "Optimieren". Nie automatisch beim Loeschen.
- Laufwerk muss SATA (AHCI, IDENTIFY Wort 169 Bit 0) oder NVMe (ONCS Bit 2) sein. USB, SD/MMC, IDE, Netz, NTFS/ext: Meldung "meldet kein TRIM".
- FAT32: freie Cluster aus der FAT. exFAT: freie Cluster aus der Zuordnungs-Bitmap (vorher zurueckgeschrieben).
- Verschluesselte Laufwerke (Geraeteverschluesselung) bekommen kein TRIM (freie Bereiche blieben erkennbar).
- Getestet: QEMU (AHCI), Befehl wird angenommen, Dateiinhalt nach TRIM unveraendert (siehe Lieferhinweis). NVMe-Weg nur kompiliert, nicht gelaufen.
- Nicht getestet auf echter SSD (4Kn-Umrechnung, grosse Laufwerke mit vielen Bereichen).

## Watchdog
- AMD-Chipsaetze mit "EFCH"-Watchdog (PCI 1022:790B, Revision >= 0x51 = Ryzen). Intel iTCO: noch nicht.
- Standardmaessig AN (Energieoptionen: "Bei Systemstillstand neu starten"). 90 s Zeit; Futter: Hauptschleife, jeder Plattenzugriff, Busy-Waits.
- Angehalten vor Standby, Herunterfahren, Neustart. Bei einer Kernel-Ausnahme bleibt er scharf (Neustart nach <= 90 s; Fehlerbild vorher lesbar).
- Hat er beim letzten Lauf zurueckgesetzt (Statusbit FIRED), bleibt er in dieser Sitzung aus.
- UNGETESTET: QEMU hat keinen AMD-FCH. Registerzugriffe stammen aus der Linux-Beschreibung.
