# Ruhezustand (Standby, ACPI S3) — Stand 11.10.2026

## Was es ist
Standby im Sinne von ACPI S3: Arbeitsspeicher bleibt unter Strom, der Rest schaltet ab. Aufwachen mit dem Netzschalter.
Kein Ruhezustand auf Platte (S4), kein "Hybrid".

## Wo man es findet
- Beenden-Fenster: "Standby (Ruhezustand)" als erste Option (nur wenn die Plattform S3 meldet).
- Energieoptionen: Netzschalter -> "Standby"; Deckel -> "Standby" (nur Laptop); "Standby nach (Min.)" fuer Netz/Akku.
- Meldet die Plattform kein S3 (kein `\_S3_` im DSDT, keine FACS, Seitentabellen ueber 4 GB), sind alle diese Punkte unsichtbar. Der Grund steht in "Details >>" der Energieoptionen und im Serial-Log (`[energie] kein Ruhezustand: ...`).
- Schlaegt das Einschlafen fehl, erscheint ein Hinweis, der Rechner laeuft normal weiter.

## Ablauf (Dateien)
| Schritt | Datei |
|---|---|
| `\_S3_`-SLP_TYP aus dem DSDT, FACS-Adresse | `acpi.c` (`acpi_s3_info`) |
| Orchestrierung, Zusatzkerne parken/wecken, MSR/MTRR/FPU, Einschlafen, Aufwachzweig | `s3.c` |
| Aufwach-Stub (Real -> Protected -> Long Mode), `s3_ctx_save/restore` | `s3_asm.asm` |
| LAPIC/IOAPIC, PIC, PIT sichern/wiederherstellen | `apic.c`, `pic.c`, `timer.c` |
| Geraete ruhen/wecken | `s3_geraete.c` |
| PCI-Konfiguration | `pci.c` (`pci_s3_sichern/wiederherstellen`) |
| AHCI, NVMe, xHCI, EHCI, USB, HDA | `ahci.c`, `nvme.c`, `xhci.c`, `ehci.c`, `usb.c`, `hda.c` |
| Netzwerkkarten | `e1000.c`, `rtl8139.c`, `rtl8168.c`, `rtl8125.c`, `igc.c`, `virtio_net.c` (`*_s3_wecken`) |
| Bedienung | `programme.c` (Beenden-Fenster, `programm_standby_jetzt`), `energie.c`, `deckel.c` |

Kurz:
1. Geraete in Ruhe: USB-Geraete abziehen, Platten leeren (FLUSH CACHE + STANDBY IMMEDIATE bzw. NVMe-Flush + Shutdown), HDA stoppen, Bildschirmmodus (Bochs/QEMU) merken, PCI-Kopfdaten sichern.
2. Zusatzkerne per NMI parken (Zustand je Kern sichern).
3. BSP-Zustand sichern, Stub nach 0x7000 kopieren, FACS-Weckvektor setzen, PWRBTN_EN, `SLP_TYP` dann `SLP_EN` schreiben.
4. Aufwachen: Firmware springt in den Stub (OVMF liefert einen 16-Bit-Schutzmodus-Zustand, der Stub normalisiert), Long Mode, `s3_ctx_restore` kehrt mitten in `s3_ruhezustand()` zurueck.
5. MSRs, TR, ggf. MTRRs (nur wenn von der Firmware nicht wiederhergestellt), LAPIC/IOAPIC/PIC/PIT, SCI_EN, Interrupts an.
6. Geraete wecken: PCI-Konfiguration zurueckschreiben (nur geaenderte Felder, Command-Register zuletzt), AHCI-Ports neu starten (COMRESET falls noetig), NVMe-Controller neu aufsetzen und Warteschlangen neu anlegen, xHCI/EHCI neu initialisieren (vorhandener Speicher wird wiederverwendet), USB-Geraete neu erkennen, HDA neu initialisieren, Netzwerkkarten neu programmieren (Ringe und Registrierung bleiben), PS/2, Bildschirmmodus, Bildschirm komplett neu senden.
7. Zusatzkerne per INIT/SIPI neu starten.

## Getestet (QEMU + OVMF, q35)
- Einschlafen/Aufwachen per Netzschalter (`system_powerdown`) und `system_wakeup`, mehrere Zyklen hintereinander, `-smp 2` und `-smp 4` (alle Zusatzkerne kommen zurueck).
- Danach: AHCI-Plattenlesen, NVMe-Lesen, Netzwerk (DHCP + Ping) mit e1000, rtl8139 und virtio-net, xHCI-Tastatur und -Maus werden neu erkannt, HDA wird neu aufgesetzt, Bild kommt wieder (Bochs-VGA-Modus + Attribut-Controller + komplette Neuuebertragung).
- Fehlerpfade: ohne `\_S3_` (`-global ICH9-LPC.disable_s3=1`) kein Standby sichtbar; schlaeft die Hardware nicht ein, laeuft alles normal weiter.

## NICHT getestet / bekannte Grenzen
- **Echte Hardware: gar nicht.** QEMU behaelt Geraetezustand beim Schlafen weitgehend, deshalb zeigt der Test vor allem, dass die Wiederherstellung nichts kaputt macht, nicht dass sie auf Hardware mit echtem Stromverlust reicht (Intel I219/I225, Realtek, NVMe-Controller, xHCI von Intel/AMD usw.).
- Grafik auf echter Hardware: es wird davon ausgegangen, dass die Firmware die Grafik beim Aufwachen wieder einrichtet und die GOP-Adresse gleich bleibt. Nur der Bochs/QEMU-Adapter wird vom Kernel selbst zurueckgesetzt. Auf einem Rechner, der die Grafik nicht selbst wiederherstellt, bleibt das Bild schwarz.
- Aufwachquellen: nur Netzschalter. Tastatur, Maus, Deckel-Aufklappen, Netzwerk und USB wecken nicht (die entsprechenden Wake-Freigaben der Geraete fehlen).
- Nicht wiederhergestellt: WLAN (Intel/MediaTek/Atheros/Realtek: Verbindung ist danach weg, Karte ggf. nicht nutzbar), Bluetooth ueber USB (wird wie USB neu erkannt, Kopplung muss neu aufgebaut werden), OHCI/UHCI-Controller, SDHCI, I2C-Touchpads (Designware), Kamera, Drucker. Wo die Geraete auf USB sitzen, hilft die USB-Neuerkennung.
- Keine Anmeldung nach dem Aufwachen (kein Sperrbildschirm).
- Prozessorkerne, die sich nach dem Aufwachen nicht melden, werden nicht mehr genutzt (Meldung im Log).
- MTRR werden nur zurueckgeschrieben, wenn sie nach dem Aufwachen vom Schnappschuss abweichen, nie in virtuellen Maschinen.
- Die Uhr (CMOS) laeuft waehrend des Schlafs weiter; der Zeitgeber des Systems (Ticks) steht.

## Diagnose (Serial-Log)
`[s3] Ruhezustand: SLP_TYP=...`, `[s3] Geraete ruhen`, `S36R` (Stub-Marken: Real, Protected, Long, Rueckkehr in C), `[s3] aufgewacht`, `[s3] PCI-Geraete angefasst: N`, `[s3] DISPI ...`, `[s3] Geraete geweckt`, `[s3] Zusatzkerne wieder da`, `[standby] wieder da`.
Bei Fehlern: `[s3] nicht eingeschlafen`, `[s3] Zusatzkerne liessen sich nicht parken`, `[s3] Zusatzkern N meldet sich nicht`.
Bleibt auf echter Hardware der Bildschirm nach "S" stehen, steckt es im Stub; nach `S36R` im Kernel.

## Nachtrag: I2C-Touchpad/-Touchscreen (Designware)
Vor dem Schlafen werden die Controller-Register (Takt-Zaehler, Schwellen, SDA-Haltezeit, Intel-LPSS-Privatregister 0x200/0x204) gesichert und nach der PCI-Wiederherstellung zurueckgeschrieben; danach bekommt jedes I2C-HID-Geraet SET_POWER(ON) und RESET, der Beruehrungszustand wird verworfen (keine festgehaltene Taste). Host-Test der Register-Sicherung: tools/i2c_s3_test. QEMU bildet keinen DesignWare-I2C-Controller nach: auf echter Hardware nicht getestet. Offen: LPSS-Clock-/Reset-Details einzelner Plattformen (AMD-ACPI-I2C ohne PCI-Eintrag wird von diesem Treiber ohnehin nicht gefunden).

## Nachtrag Dez 2026: Aufwachen durch das Mobilfunkmodul (Anruf, auf Wunsch SMS)
**Ungetestet auf echter Hardware.** QEMU weckt nicht per USB-Geraet, deshalb ist nur geprueft, dass der Standby ohne die Option unveraendert funktioniert und die Option ohne Modem nicht erscheint. Reine Funktion getestet: `tools/prw_test.c` (liest `_PRW` aus AML).

- Bedienung: Systemsteuerung > Mobilfunk, nur sichtbar, wenn die Plattform Standby (S3) anbietet. "Bei Anruf aus dem Standby aufwecken" (aus), darunter "Auch bei SMS aufwecken" (aus; nur mit der ersten Option waehlbar). Einstellung in `C:\WIN95OS\SYSTEM\MOBIL.CFG` (`WECKEN=`). Hinter "Details >>" steht, ob der Weg gesetzt wurde, warum nicht, und wer zuletzt geweckt hat.
- Ablauf (`aufwachen.c`, aus `s3_geraete.c`): (1) vor dem Abziehen der USB-Geraete: das Modem muss am Root-Port haengen und Remote-Wakeup anbieten, dann `SET_FEATURE(DEVICE_REMOTE_WAKEUP)`; ohne SMS-Wunsch `AT+CNMI=0,0,0,0,0`, damit nur Anrufe melden (die SMS bleiben im Modul und werden nach dem Aufwachen abgeholt, das Modem wird danach neu eingerichtet). (2) Nach dem Abziehen: Root-Port des xHCI in U3 (`xhci_port_suspendieren`), PME des Controllers (`pci_pme_setzen`, nur aus D0), das GPE aus dem `_PRW` des Controllers in der DSDT/den SSDTs (`prw_kern.h`, `power_gpe_wecken`). (3) Beim Aufwachen: alles wieder sperren, PME-/GPE-Status merken; danach laeuft der bisherige Weg (Controller zuruecksetzen, USB neu erkennen).
- Nicht umgesetzt: Modem hinter einem Hub; Controller nicht am Hauptbus (Bus 0); GPE ausserhalb des GPE0-Blocks; `_PRW` als Package mit Geraete-Verweis; ein Controller, der PME nur aus D3 meldet; Stoppen der Endpunkte vor dem Suspend (das Modem ist zu diesem Zeitpunkt schon abgezogen); Konfiguration ueber einen Interpreter (der Parser liest nur die ueblichen drei Formen von `_PRW`).
- Offen auf Hardware: ob der Controller die Weckung aus dem Suspend an PME weitergibt, ob die Plattform das GPE wirklich mit PME verknuepft, ob das Modem in U3 weckt. Meldet die Plattform keinen Weg, steht der Grund unter "Details >>" und das Verhalten bleibt wie vorher.
- Ebenfalls: das Modem erkennt den Anruf nur, wenn es selbst im Suspend aufwecken darf; viele Module tun das nur nach einem herstellerspezifischen AT-Befehl, der hier nicht gesendet wird.
