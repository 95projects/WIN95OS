# Realtek-Kartenleser (rtsx) - Stand

Implementiert: RTS5227 (10EC:5227) und RTS522A (10EC:522A); SD/SDHC/SDXC, 4-Bit, 25 MHz,
DMA (bis 128 Sektoren pro Transfer), Lesen und Schreiben, Karte einstecken/entfernen (Polling 50 ms),
Schreibschutzschalter. Laufwerksnummern 36..37.

NICHT GETESTET: Es gibt kein QEMU-Modell. Nur kompiliert und per Regressionsboot (ohne Leser) geprueft.

Bewusst weggelassen: Ueberstrom-Schutz (OCP), LTR/L1SS, herstellerspezifische PCI-Config-Register
(0x724/0x814), UHS-I-Modi, MMC/Memory Stick, High-Speed (CMD6).

Andere Realtek-IDs (5209, 5229, 5249, 524A, 525A, 5260, 5261, 5228, 5264, 5286, 5287, 5289)
erscheinen im Geraete-Manager als "Treiber fehlt noch" mit PCI-ID.
Bei Fehlern zeigt der Geraete-Manager die Stufe, in der die Initialisierung stehen blieb:
10 Strom/Start, 11 Takt (400 kHz-Modus), 12 CMD0, 13 CMD8, 14 ACMD41, 15 CMD2/CMD3, 16 CMD9,
17 CMD7/CMD16, 18 ACMD6 (4-Bit), 19 Takt 25 MHz, 20 fertig.
