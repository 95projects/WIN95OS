# NVMe — Speicher-Bug auf echter Hardware/VirtualBox (nicht QEMU)

## Meldung des Nutzers

> es gibt noch einen Bug bei NVME (nur echte Hardware und VirtualBox, Qemu
> glaub ich nicht) und zwar: wenn man etwas speichern will schlägt es fehl
> (genaue Meldung/Log hab ich nicht)

Kein genauer Fehlercode verfügbar — `kommando_ausfuehren()` in `nvme.c`
protokolliert bei einem Fehlschlag zwar bereits `[nvme] Fehlerstatus:
Typ=X Code=0xYY` (NVMe-Spezifikation 4.6.1), aber NUR über
`serial_debug_print()` — also über die physische COM1-Leitung. Auf
echter Hardware ohne angeschlossenes Serial-Terminal ist das für den
Nutzer unsichtbar, exakt das beschriebene Problem ("Log hab ich
nicht"). Das ist selbst schon eine Beobachtungslücke, aber nicht die
Ursache des eigentlichen Bugs.

## Untersuchung

`nvme_read_sectors()`/`nvme_write_sectors()` laufen beide durch dieselbe
`nvme_transfer()` → `prp_bauen()` → `kommando_ausfuehren()`-Kette
(`nvme.c`), unterscheiden sich nur im Opcode
(`NVME_CMD_WRITE`/`NVME_CMD_READ`). Kein Unterschied dort erklärt eine
Asymmetrie zwischen Lesen und Schreiben.

Der Unterschied liegt eine Ebene höher, in `fat32.c`:

- **Alle Lesepfade** (`fat32_mount()`, `fat32_next_cluster()`,
  `fat32_set_cluster()`, `fat32_write_selftest()`, ...) benutzen
  ausschließlich **statische** Puffer (`fs.sector_buf`, `fs.cluster_buf`,
  `static uint8_t raus[4096]`/`rein[4096]`) — Teil des Kernel-Images,
  vom Bootloader zusammen mit dem restlichen Kernel geladen.
- **`fat32_write_file()`** — der Pfad, über den ein "Speichern" in einer
  App tatsächlich läuft — benutzt dagegen `uint8_t cbuf[4096]` als
  **lokale Stack-Variable**, die einzige Nicht-DMA-Alloc-Quelle für
  einen Schreib-Datenpuffer im ganzen Projekt.

Beide Fälle laufen für ihre physische Adressumrechnung durch
`dma_phys()` (`dma.c`), und zwar über deren "langsamen Pfad" (echte
Seitentabellen-Auflösung via `vmm_virt_to_phys()`) — DENN sowohl
statische Kernel-Arrays als auch Stack-Variablen liegen im
Higher-Half-Adressraum, nicht im Identity-Bereich von
`dma_alloc()`/`dma_alloc_page()` (siehe dortiger Fast-Path-Check
`virt < 4 GB`).

**Der gefundene Bug:** `dma_phys()` hat den Rückgabewert dieses
langsamen Pfads bisher IMMER auf `uint32_t` gekappt — unabhängig davon,
welche echte physische Adresse die Seitentabelle geliefert hat. Für
`dma_alloc()`-Speicher ist das unproblematisch (per Konstruktion immer
< 4 GB, siehe `dma_alloc_page()` und `PMM_OBERGRENZE` in `pmm.c` = 3,5
GB). Für "normale" Kernel-/Stack-Zeiger gilt diese Garantie aber NICHT:
Der Bootloader lädt den kompletten Kernel (Code, Daten, UND den
Kernel-Stack — er liegt laut `entry.asm`/`bootx64.c`-Kommentar direkt
am oberen Ende desselben Blocks) per
`AllocatePages(AllocateAnyPages, ...)` — **ohne jede Obergrenze**
(`boot/bootx64.c`). Auf einer Maschine mit genug RAM darf die
UEFI-Firmware diesen Block irgendwo im physischen Adressraum platzieren,
auch oberhalb von 4 GB. Landet er dort, lieferte die alte `dma_phys()`
für JEDEN normalen Kernel-/Stack-Zeiger eine zufällige, falsche
32-Bit-Adresse zurück, statt ehrlich zu scheitern oder die echte
64-Bit-Adresse zu benutzen (die NVMe-PRP-Felder sind `uint64_t` und
könnten sie korrekt verarbeiten).

**Warum das zu Nutzern passt, die "nur echte Hardware und VirtualBox,
QEMU glaub ich nicht" melden:** Der mitgelieferte `make test-nvme`
läuft mit `-m 2048M` — bei nur 2 GB RAM gibt es physisch gar keine
Adresse oberhalb von 4 GB, die Firmware KANN den Kernel dort also nie
platzieren, der Bug kann in dieser Konfiguration prinzipiell nie
auftreten. Echte Rechner und typische VirtualBox-VMs haben üblicherweise
deutlich mehr als 4 GB RAM zugewiesen — dort kann OVMF/die reale
UEFI-Firmware den irgendwo-im-RAM-Block durchaus oberhalb von 4 GB
wählen.

**Ehrlich offen:** Dass GENAU dieser Mechanismus (und nicht z.B. ein
kompletter Kernel-Ladeort oberhalb 4 GB, was dann auch die
LESE-Pfade träfe, die aber laut Nutzer funktionieren) die konkrete
Ursache ist, ist eine gut begründete, aber NICHT durch einen
reproduzierten Fehlschlag bestätigte Diagnose — dem Nutzer lag keine
genaue Fehlermeldung vor, und dieselbe Umgebung (2 GB RAM in der
Sandbox) kann eine physische Adresse oberhalb 4 GB grundsätzlich nicht
erzeugen, der Fehlerfall ließ sich hier also nicht live nachstellen.
Der Bug selbst (`dma_phys()` kappt eine echte 64-Bit-Adresse auf 32
Bit statt korrekt durchzureichen) ist aber unabhängig davon ein
echter, durch Code-Audit bestätigter Fehler, der genau in diese
Symptomatik passt (Bootloader ohne Adressobergrenze, Stack als einzige
betroffene Schreib-Datenquelle, Nichtreproduzierbarkeit bei wenig RAM).

## Fix

`dma_phys()` (`dma.c`/`dma.h`) gibt jetzt `uint64_t` zurück und kappt
den langsamen (Seitentabellen-)Pfad nicht mehr auf 32 Bit. Der schnelle
Pfad (`dma_alloc()`-Speicher, immer < 4 GB) ist unverändert korrekt.
Aufrufer, die selbst nur 32-Bit-Hardware bedienen (UHCI, e1000,
virtio-net — siehe deren eigene "dma_phys() garantiert < 4 GB"-
Kommentare) bleiben unverändert korrekt, weil sie ausschließlich mit
`dma_alloc()`-Speicher arbeiten (Fast Path, nie betroffen). NVMe/AHCI/
xHCI (echte 64-Bit-PRP-/Adressfelder) bekommen jetzt im Bedarfsfall
auch wirklich eine korrekte Adresse oberhalb 4 GB statt einer
zufälligen falschen.

## Nebenbefund (nicht behoben, dokumentiert)

`serial_debug_print()`-Meldungen (inkl. des NVMe-Fehlerstatus) sind auf
echter Hardware ohne Serial-Terminal nicht einsehbar. Für eine
zukünftige, für den Nutzer sichtbare Fehlerdiagnose bräuchte es einen
Weg, solche Laufzeitfehler auch auf dem Bildschirm (z.B. per Dialog
oder einem einsehbaren Systemprotokoll) zu zeigen — bewusst NICHT Teil
dieser Änderung, um sie klein und nachvollziehbar zu halten. Falls das
Problem nach diesem Fix weiter auftritt, wäre das der naheliegende
nächste Schritt, um die exakte `Typ=X Code=0xYY`-Meldung überhaupt erst
sichtbar zu machen.

## Getestet

- `make clean && make`: sauber, keine neuen Warnungen in `dma.c`,
  `dma.h`, `nvme.c` oder einem der anderen `dma_phys()`-Aufrufer.
- QEMU-Regression (IDE, `q35,i8042=on`, 512 MB): sauberer Boot bis
  Desktop, `[OK] FAT32 Schreibzugriff (Selbsttest bestanden)`.
- QEMU mit echtem `-device nvme` (`make test-nvme`-Konfiguration,
  2048 MB, per Skript automatisiert über die serielle EFI-Shell
  gebootet): `[nvme] CAP=... MQES=07FF gewaehlte_Tiefe=0040`,
  `[OK] NVMe-Laufwerk erkannt`, `[OK] FAT32 Dateisystem gemountet`,
  `[OK] FAT32 Schreibzugriff (Selbsttest bestanden)` — keine Regression.
- NICHT getestet: der eigentliche gemeldete Fehlerfall selbst (weder
  hier reproduziert — s.o., 2 GB RAM kann die Ursache nicht auslösen —
  noch auf echter Hardware/VirtualBox durch diese Sitzung verifiziert).

## Falls der Bug weiter auftritt

Bitte beim nächsten Mal, wenn möglich, die serielle Ausgabe mitschneiden
(z.B. über ein am COM-Port angeschlossenes Terminal bzw. in VirtualBox
über "Serial Port -> An Datei ausgeben" in den VM-Einstellungen) und
nach einer Zeile `[nvme] Fehlerstatus: Typ=... Code=0x...` suchen — das
würde den genauen NVMe-Statuscode liefern und eine gezielte
Nachbesserung erlauben, statt erneut nur aus dem Code heraus zu raten.

## MDTS und VMD (2026-11-15)
- Identify Controller (CNS 1) wird jetzt gelesen: MDTS begrenzt die Befehlsgroesse (hoechstens 256 KB wegen der PRP-Liste);
  groessere Auftraege teilt `nvme_transfer_roh`. Ohne Antwort 32 KB. Anlass: fat32.c liest zusammenhaengende Cluster am Stueck.
- Intel VMD: rohe Domaene wird selbst eingerichtet (Busse + Speicher aus MEMBAR1), siehe HARDWARE_NOV2026.md.
